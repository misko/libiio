/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Loopback fixture. Real iiOD lexer, parser, bounded scheduler and wire codec.
 * Only board operations are replaced. The XML context cannot access hardware. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <signal.h>
#include <stdlib.h>
#include "ops.h"
#include "thread-pool.h"
#include "spf-processed-device.h"

bool server_demux;
struct thread_pool *main_thread_pool;
static const char *scenario;
struct timeline {
	const struct spf_processed_plan *plan;
	uint64_t now;
	unsigned visits;
	bool acquired;
};
static int admit(void *opaque, const struct spf_processed_target *t)
{
	(void)opaque;
	return t->readers == 1 || t->readers == 2 || t->readers == 4 ||
		t->readers == 6 || t->readers == 8 ? 0 : -EOPNOTSUPP;
}
static int start(void *opaque, const struct spf_processed_plan *plan, struct spf_processed_caps *c)
{
	struct timeline *t=opaque;
	assert(!t->acquired);
	t->acquired=true; t->plan=plan; t->now=UINT32_MAX-650000ULL;
	memset(c->boot_id,0x11,16); memcpy(c->plan_sha256,plan->digest,32);
	c->counter_epoch=9; c->anchor_sample=t->now;
	c->anchor_flags=SPF_PROC_MONOTONIC; c->monotonic_before_ns=1000; c->monotonic_after_ns=1010;
	c->rate_hz=SPF_PROC_RATE; c->rx_mask=1; c->readers=15;
	for (unsigned i=0;i<4;i++) c->metrics[i]=SPF_PROC_LOCK | SPF_PROC_CFO;
	return 0;
}
static int recall(void *opaque,unsigned index,struct spf_scan_radio_receipt *r)
{
	struct timeline *t=opaque;
	assert(t->acquired && index==t->visits++ % t->plan->count);
	if (!strcmp(scenario,"recall-fault") && t->visits==2) return -ETIMEDOUT;
	r->frequency_hz=t->plan->targets[index].profile.frequency_hz+1;
	r->counter_before=t->now++; r->load_after=t->now++; r->recall_before=t->now++; r->counter_after=t->now++;
	return 0;
}
static int capture(void *opaque,const struct spf_processed_target *target, uint64_t earliest,
		   struct spf_processed_batch *b)
{
	struct timeline *t=opaque;
	assert(t->acquired && earliest>t->now);
	b->arm=earliest+3; b->stop=b->arm+target->dwell_samples;
	b->covered_end=b->stop; b->flags=SPF_PROC_ARMED; t->now=b->stop+1;
	if (!strcmp(scenario,"slow")) usleep(120000);
	if (!strcmp(scenario,"empty")) return 0;
	if (!strcmp(scenario,"full")) {
		b->flags |= SPF_PROC_FULL | SPF_PROC_UNKNOWN_LOSS;
		b->covered_end-=1000; b->dropped=2;
	}
	for (enum spf_processed_kind k=SPF_PROC_XYZ; k<=SPF_PROC_EDGE; k++) {
		if (!(target->readers & SPF_PROC_READER(k))) continue;
		struct spf_processed_record *r=&b->rows[b->count++];
		struct spf_processed_observation *o=&r->payload.observation;
		r->kind=k;
		o->event=o->first=b->arm+16000; o->end=o->first+800;
		o->metrics=SPF_PROC_LOCK|SPF_PROC_CFO; o->lock_flags=SPF_PROC_LOCKED; o->cfo_hz=-321;
		if (k==SPF_PROC_XYZ) {
			for (unsigned i=0;i<3;i++) {
				o->fields.xyz.mask[i]=UINT64_MAX; o->fields.xyz.value[i]=1+i;
			}
		} else if (k==SPF_PROC_EDGE) {
			o->fields.edge.phase_q16=UINT64_C(713)<<16; o->fields.edge.confirmation=2;
			o->fields.edge.rank=1; o->fields.edge.margin_ppm=75000;
		} else {
			o->fields.id.mask=k==SPF_PROC_CODE5 ? 0x7fff : 0xffff;
			o->fields.id.value=k==SPF_PROC_CODE5 ? 0x61 : 0xbeef;
			o->fields.id.contributing_frames=3; o->fields.id.checks=SPF_PROC_REPEAT_CONFIRMED;
		}
	}
	if (!strcmp(scenario,"bad-row")) b->rows[0].payload.observation.end=b->arm-10;
	return 0;
}
static int restore(void *opaque, struct spf_processed_terminal *end)
{
	struct timeline *t=opaque;
	assert(t->acquired); t->acquired=false;
	end->final_counter=t->now++;
	if (!strcmp(scenario,"restore-fault")) return -EIO;
	end->restore_before=t->now++; end->restore_after=t->now++; end->restored=true;
	return 0;
}
int spf_processed_device_lock(const struct iio_context *ctx)
{
	(void)ctx;
	int fd=open("/dev/null",O_RDONLY|O_CLOEXEC);
	return fd<0 ? -errno : fd;
}
int spf_processed_device_geometry(const struct iio_context *ctx, uint8_t *wire)
{
	(void)ctx;
	return spf_processed_geometry(wire,0x53434e31U,0x10001U,true,15,255);
}
int spf_processed_device_caps(const struct iio_context *ctx,uint8_t *wire)
{
	(void)ctx;
	return spf_processed_discover(wire,SPF_PROC_DISCOVERY_BYTES,15);
}
int spf_processed_device_request(const struct iio_context *ctx, const uint8_t *wire, size_t n,
				 bool check_only, uint8_t **result, size_t *bytes)
{
	struct timeline t={0};
	struct spf_processed_backend b={.context=&t,.readers=15,.admit=admit,.start=start,
		.recall=recall,.capture=capture,.restore=restore};
	(void)ctx;
	if (check_only) {
		struct spf_processed_plan p;
		int rc=spf_processed_plan_decode(&p,wire,n);
		return rc ? rc : spf_processed_check(&b,&p);
	}
	int rc=spf_processed_run(&b,wire,n,result,bytes);
	assert(!t.acquired);
	return rc;
}
struct connection { struct iio_context *ctx; int fd; };
static void serve(struct thread_pool *pool, void *arg)
{
	struct connection *c=arg;
	interpreter(c->ctx,c->fd,c->fd,false,true,false,false,pool,NULL,0);
	close(c->fd); free(c);
}
int main(int argc, char **argv)
{
	assert(argc==2);
	scenario=argv[1];
	assert(!strcmp(scenario,"normal") || !strcmp(scenario,"bad-row") || !strcmp(scenario,"slow") || !strcmp(scenario,"recall-fault") ||
	       !strcmp(scenario,"restore-fault") || !strcmp(scenario,"full") || !strcmp(scenario,"empty"));
	const char xml[] = "<!DOCTYPE context [<!ELEMENT context (device*)><!ELEMENT device EMPTY>"
		"<!ATTLIST context name CDATA #REQUIRED><!ATTLIST device id CDATA #REQUIRED>]>"
		"<context name=\"xml\"><device id=\"dev0\"/></context>";
	struct iio_context *ctx=iio_create_xml_context_mem(xml,sizeof(xml)-1);
	assert(ctx);
	signal(SIGPIPE,SIG_IGN); alarm(60);
	main_thread_pool=thread_pool_new(); assert(main_thread_pool);
	int listener=socket(AF_INET,SOCK_STREAM,0); assert(listener>=0);
	struct sockaddr_in address={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
	assert(!bind(listener,(struct sockaddr*)&address,sizeof(address)));
	assert(!listen(listener,4));
	socklen_t len=sizeof(address);
	assert(!getsockname(listener,(struct sockaddr*)&address,&len));
	printf("%u\n",ntohs(address.sin_port)); fflush(stdout);
	for (;;) {
		int fd=accept(listener,NULL,NULL);
		if (fd<0 && errno==EINTR) continue;
		assert(fd>=0);
		struct connection *c=malloc(sizeof(*c)); assert(c);
		*c=(struct connection){.ctx=ctx,.fd=fd};
		assert(!thread_pool_add_thread(main_thread_pool,serve,c,"proc60_fixture"));
	}
}
