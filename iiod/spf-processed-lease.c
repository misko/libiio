/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _POSIX_C_SOURCE 200809L
#include "spf-processed-lease.h"
#include "spf-processed-device.h"
#include "spf-processed-wire.h"
#include "ops.h"
#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Hold the claim during both host setup and restoration. A failed client may
 * present the secret on a new connection to fence delayed work. No expiration
 * is possible during a run, including radio cleanup. */
enum state { EMPTY, CLAIMED, RUNNING, FENCED };
static struct {
	enum state state;
	struct parser_pdata *owner;
	uint64_t session, generation;
	char secret[32];
	int lockfd;
	time_t expiration;
} claim;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static time_t now_seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC,&t);
	return t.tv_sec;
}
static void clear(void)
{
	close(claim.lockfd);
	memset(&claim,0,sizeof(claim));
}
static void expire(void)
{
	if (claim.state!=EMPTY && claim.state!=RUNNING && now_seconds()>=claim.expiration)
		clear();
}
static int decimal_id(const char *token, uint64_t *number)
{
	uint64_t out=0;
	for (const char *p=token;*p;p++) {
		if (*p<'0' || *p>'9' || out>(UINT64_MAX-(unsigned)(*p-'0'))/10) return -EINVAL;
		out=out*10+(unsigned)(*p-'0');
	}
	if (!out) return -EINVAL;
	*number=out;
	return 0;
}
static int matches(const char *secret)
{
	unsigned diff=0;
	for (unsigned i=0;i<32;i++) diff|=(unsigned)(claim.secret[i]^secret[i]);
	return !diff;
}
int spf_processed_lease(struct parser_pdata *p,enum spf_processed_lease_command cmd,
			const char *sid,const char *gen,const char *secret)
{
	uint64_t session,generation;
	if (decimal_id(sid,&session) || decimal_id(gen,&generation) || strlen(secret)!=32)
		return -EINVAL;
	for (unsigned i=0;i<32;i++)
		if (!((secret[i]>='0' && secret[i]<='9') || (secret[i]>='a' && secret[i]<='f')))
			return -EINVAL;
	int rc=0;
	pthread_mutex_lock(&mutex);
	expire();
	if (cmd==SPF_PROC_CLAIM) {
		if (claim.state!=EMPTY) rc=-EBUSY;
		else {
			int fd=spf_processed_device_lock(p->ctx);
			if (fd<0) rc=fd;
			else {
				claim.state=CLAIMED; claim.owner=p; claim.session=session;
				claim.generation=generation; memcpy(claim.secret,secret,sizeof(claim.secret));
				claim.lockfd=fd; claim.expiration=now_seconds()+600;
			}
		}
	} else if (claim.state==EMPTY || claim.session!=session || claim.generation!=generation ||
		   !matches(secret)) rc=-ESTALE;
	else if (claim.state==RUNNING) rc=-EINPROGRESS;
	else if (cmd==SPF_PROC_IDLE) {
		claim.state=FENCED; claim.expiration=now_seconds()+600;
	} else if (claim.state!=FENCED) rc=-EPERM;
	else clear();
	pthread_mutex_unlock(&mutex);
	return rc;
}
int spf_processed_lease_begin(struct parser_pdata *p,const uint8_t *request,size_t n)
{
	if (n<24 || memcmp(request,"P60Q",4)) return -EINVAL;
	pthread_mutex_lock(&mutex);
	expire();
	int rc=0;
	if (claim.state!=CLAIMED || claim.owner!=p ||
	    claim.session!=get64(request+8) || claim.generation!=get64(request+16)) rc=-EACCES;
	else claim.state=RUNNING;
	pthread_mutex_unlock(&mutex);
	return rc;
}
void spf_processed_lease_end(void)
{
	pthread_mutex_lock(&mutex);
	claim.state=FENCED; claim.expiration=now_seconds()+600;
	pthread_mutex_unlock(&mutex);
}
void spf_processed_lease_disconnect(struct parser_pdata *p)
{
	pthread_mutex_lock(&mutex);
	if (claim.owner==p) claim.owner=NULL;
	pthread_mutex_unlock(&mutex);
}
