/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _POSIX_C_SOURCE 200809L
#include "spf-processed-device.h"
#include "spf-processed-wire.h"
#include "spf-processed-rows.h"
#include <iio.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define BIT1_BASE 0x7c460000
#define BIT1_MAP_BYTES 0x10000
#define BIT1_MAGIC 0x42495431U
#define SCN1_MAGIC 0x53434e31U
#define RX_XYZ_IF UINT64_C(1341810376)
#define LEGACY_ROWS 40U
#define EXTENDED_ROWS 96U
#define CLOCK_TIMEOUT_NS UINT64_C(1000000000)
/* SCN1 may drain the last fully supported observation after acquisition ends. */
#define SCN1_DRAIN_TIMEOUT_NS UINT64_C(10000000)
static pthread_mutex_t owner = PTHREAD_MUTEX_INITIALIZER;

struct device {
	const struct iio_context *ctx;
	volatile uint32_t *io;
	int fd;
	struct spf_scan_radio radio;
	uint64_t anchor, snapshot_time, saved_lo;
	bool extended, active; /* active means this owner asserted ARM */
	uint32_t readers, initial_mode, initial_window;
};
static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC,&t);
	return (uint64_t)t.tv_sec*1000000000U+(unsigned)t.tv_nsec;
}
static void pause_us(unsigned microseconds)
{
	struct timespec t = {0,(long)microseconds*1000};
	while (nanosleep(&t,&t) && errno == EINTR) {}
}
static uint32_t read_reg(struct device *d, unsigned offset)
{
	uint32_t value = d->io[offset/4];
	__sync_synchronize();
	return value;
}
static void write_reg(struct device *d, unsigned offset, uint32_t value)
{
	d->io[offset/4] = value;
	__sync_synchronize();
}
static uint64_t frozen_time(struct device *d, unsigned offset)
{
	uint64_t lo=read_reg(d,offset);
	return lo | ((uint64_t)read_reg(d,offset+4)<<32);
}
static int handshake(struct device *d, bool arm)
{
	uint64_t timeout = now_ns()+CLOCK_TIMEOUT_NS;
	uint64_t previous_arm = arm ? frozen_time(d,0x20) : 0;
	if (arm && (read_reg(d,4) || (read_reg(d,8)&1))) return -EBUSY;
	write_reg(d,4,arm);
	if (arm) d->active = true;
	do {
		uint32_t status = read_reg(d,8)&3;
		if (status == (arm ? 1U : 2U) ||
		    (arm && status==2U && frozen_time(d,0x20)!=previous_arm)) {
			d->active = arm;
			return 0;
		}
		pause_us(100);
	} while (now_ns()<timeout);
	return -ETIMEDOUT;
}
static bool physical_rx1(const struct iio_device *adc)
{
	static const char *const names[] = {"voltage0","voltage1","voltage2","voltage3"};
	for (unsigned i=0; i<4; i++) {
		const struct iio_channel *c = iio_device_find_channel(adc,names[i],false);
		bool exists = c && iio_channel_is_scan_element(c) && iio_channel_get_index(c)==(long)i;
		if (exists != (i<2)) return false;
	}
	return true;
}
static void disconnect(struct device *d)
{
	if (d->io) munmap((void *)d->io,BIT1_MAP_BYTES);
	if (d->fd>=0) close(d->fd);
}
static int probe(struct device *d, const struct iio_context *ctx)
{
	*d=(struct device){.ctx=ctx,.fd=-1};
	const struct iio_device *adc = iio_context_find_device(ctx,"cf-ad9361-lpc");
	if (strcmp(iio_context_get_name(ctx),"local") || !adc || !physical_rx1(adc))
		return -EOPNOTSUPP;
	d->fd = open("/dev/tandem-agc-events",O_RDWR|O_CLOEXEC);
	if (d->fd<0) return -errno;
	int rc = spf_scan_radio_init(&d->radio,d->fd,NULL);
	if (!rc) rc = spf_scan_radio_bank_supported(&d->radio,true);
	if (rc) return rc;
	int mem=open("/dev/mem",O_RDWR|O_SYNC|O_CLOEXEC);
	if (mem<0) return -errno;
	void *map=mmap(NULL,BIT1_MAP_BYTES,PROT_READ|PROT_WRITE,MAP_SHARED,mem,BIT1_BASE);
	int map_errno=errno;
	close(mem);
	if (map==MAP_FAILED) return -map_errno;
	d->io=map;
	if (read_reg(d,0)!=BIT1_MAGIC || read_reg(d,0x30)!=0x10001 ||
	    read_reg(d,0x14)!=LEGACY_ROWS || read_reg(d,0x1c)!=16) return -EPROTONOSUPPORT;
	d->readers=SPF_PROC_READER(SPF_PROC_XYZ);
	if (read_reg(d,0x38)==SCN1_MAGIC) {
		if (read_reg(d,0x48)!=EXTENDED_ROWS || read_reg(d,0x4c)!=32)
			return -EPROTONOSUPPORT;
		d->extended=true;
		d->readers = IIOD_SCN1_QUALIFIED_READERS & read_reg(d,0x3c);
	}
	return 0;
}
static int admit(void *opaque, const struct spf_processed_target *t)
{
	struct device *d=opaque;
	uint32_t channel_mask=d->extended ? IIOD_SCN1_CHANNEL_MASK : 2;
	if (!t->channel || t->channel>8 || !(channel_mask & (1U<<(t->channel-1))) ||
	    (t->readers & ~d->readers)) return -EOPNOTSUPP;
	uint64_t center;
	switch (t->readers) {
	case SPF_PROC_READER(SPF_PROC_XYZ):
		center = RX_XYZ_IF;
		break;
	case SPF_PROC_READER(SPF_PROC_CODE5):
	case SPF_PROC_READER(SPF_PROC_D24):
	case SPF_PROC_READER(SPF_PROC_CODE5) | SPF_PROC_READER(SPF_PROC_D24):
		center = UINT64_C(1308476563);
		break;
	case SPF_PROC_READER(SPF_PROC_EDGE):
		center = t->side==1 ? UINT64_C(1209687500) : UINT64_C(1440312500);
		break;
	default:
		return -EOPNOTSUPP;
	}
	center=center-UINT64_C(250000000)+(t->channel-1)*UINT64_C(250000000);
	return t->profile.frequency_hz>=center-2 && t->profile.frequency_hz<=center+2 ?
		0 : -EOPNOTSUPP;
}
static int read_boot_id(uint8_t *id)
{
	char uuid[38]={0};
	FILE *f=fopen("/proc/sys/kernel/random/boot_id","r");
	if (!f) return -errno;
	bool ok = fgets(uuid,sizeof(uuid),f)!=NULL;
	fclose(f);
	if (!ok || strlen(uuid)<36) return -EPROTO;
	for (unsigned i=0,j=0; j<16; j++) {
		if (i==8 || i==13 || i==18 || i==23) {
			if (uuid[i++]!='-') return -EPROTO;
		}
		unsigned byte;
		if (sscanf(uuid+i,"%2x",&byte)!=1) return -EPROTO;
		id[j]=(uint8_t)byte; i+=2;
	}
	return 0;
}
static int front_end(struct device *d)
{
	const struct iio_device *phy=iio_context_find_device(d->ctx,"ad9361-phy");
	const struct iio_device *adc=iio_context_find_device(d->ctx,"cf-ad9361-lpc");
	const struct iio_channel *rx=phy ? iio_device_find_channel(phy,"voltage0",false) : NULL;
	const struct iio_channel *lo=phy ? iio_device_find_channel(phy,"altvoltage0",true) : NULL;
	const struct iio_channel *in=adc ? iio_device_find_channel(adc,"voltage0",false) : NULL;
	long long rate,pl_rate,bw,orig;
	bool fir, powerdown;
	uint32_t gpio;
	if (!rx || !lo || !in) return -ENODEV;
	if (iio_channel_attr_read_longlong(rx,"sampling_frequency",&rate) ||
	    iio_channel_attr_read_longlong(in,"sampling_frequency",&pl_rate) ||
	    iio_channel_attr_read_longlong(rx,"rf_bandwidth",&bw) ||
	    iio_channel_attr_read_bool(rx,"filter_fir_en",&fir) ||
	    iio_channel_attr_read_bool(lo,"powerdown",&powerdown) ||
	    iio_channel_attr_read_longlong(lo,"frequency",&orig) || orig <= 0 ||
	    iio_device_reg_read((struct iio_device *)adc,0x800000bc,&gpio))
		return -EIO;
	if (rate!=SPF_PROC_RATE || pl_rate!=rate || bw!=56000000 || fir || powerdown || (gpio&1))
		return -ERANGE;
	d->saved_lo=(uint64_t)orig;
	return 0;
}
static int snapshot(struct device *d)
{
	uint64_t t=now_ns();
	/* The 32-bit kernel counter cannot disambiguate a 71.58s wall-clock pause. */
	if (t-d->snapshot_time >= UINT64_C(70000000000)) return -ESTALE;
	uint64_t next;
	int rc=spf_scan_radio_snapshot(&d->radio,d->anchor,&next);
	if (!rc) { d->anchor=next; d->snapshot_time=t; }
	return rc;
}
static int wait_counter(struct device *d, uint64_t target)
{
	uint64_t deadline=now_ns()+CLOCK_TIMEOUT_NS;
	do {
		int rc=snapshot(d);
		if (rc || d->anchor>=target) return rc;
		uint64_t us=(target-d->anchor)/60;
		pause_us(us>1000 ? 1000 : us>100 ? (unsigned)us-50 : 10);
	} while (now_ns()<deadline);
	return -ETIMEDOUT;
}
static int restore(void *opaque, struct spf_processed_terminal *t)
{
	struct device *d=opaque;
	int cleanup = 0;
	if (d->active) cleanup = handshake(d,false);
	if (d->extended) {
		write_reg(d,0x40,d->initial_mode);
		write_reg(d,0x44,d->initial_window);
		if (read_reg(d,0x40)!=d->initial_mode || read_reg(d,0x44)!=d->initial_window)
			cleanup = -EIO;
	}
	t->final_counter=d->anchor;
	bool stale=d->snapshot_time && now_ns()-d->snapshot_time>=UINT64_C(70000000000);
	struct spf_scan_radio_release_receipt receipt = {0};
	int rc = spf_scan_radio_release(&d->radio,d->anchor,&receipt);
	if (rc || stale) return rc ? rc : -ESTALE;
	uint64_t mismatch=receipt.frequency_hz>d->saved_lo ? receipt.frequency_hz-d->saved_lo :
		d->saved_lo-receipt.frequency_hz;
	if (cleanup || mismatch>2) return cleanup ? cleanup : -EREMOTEIO;
	t->restore_before=receipt.counter_before; t->restore_after=receipt.counter_after;
	t->restored=true;
	return 0;
}
static int start(void *opaque, const struct spf_processed_plan *p, struct spf_processed_caps *caps)
{
	struct device *d=opaque;
	struct spf_scan_radio_profile profiles[SPF_PROC_TARGETS];
	int rc=front_end(d);
	if (!rc) rc=read_boot_id(caps->boot_id);
	if (rc) return rc;
	if (read_reg(d,4) || (read_reg(d,8)&1)) return -EBUSY;
	if (d->extended) { d->initial_mode=read_reg(d,0x40); d->initial_window=read_reg(d,0x44); }
	rc=spf_scan_radio_acquire(&d->radio,SPF_PROC_RATE,2,ADI_RX_COUNTER_SCAN_MASK_RX1);
	if (rc) return rc;
	for (unsigned i=0;i<p->count;i++) profiles[i]=p->targets[i].profile;
	rc=spf_scan_radio_configure_bank(&d->radio,profiles,p->count,true);
	/* A short arm/seal latches a full native counter for extending the Fast
	 * Lock driver's low 32 bits. It is outside all requested visits. */
	uint64_t before=0;
	uint64_t began=now_ns();
	if (!rc) rc=spf_scan_radio_snapshot(&d->radio,0,&before);
	if (!rc && d->extended) write_reg(d,0x40,0);
	if (!rc) rc=handshake(d,true);
	if (!rc) rc=handshake(d,false);
	if (!rc) {
		uint64_t frozen=frozen_time(d,0x28);
		d->anchor=frozen; d->snapshot_time=now_ns();
		caps->monotonic_before_ns=d->snapshot_time;
		rc=snapshot(d);
		caps->monotonic_after_ns=now_ns();
		/* The separately latched 64-bit FPGA and low 32-bit kernel counters
		 * must agree inside this measured wall-clock interval. Allow 1%
		 * clock tolerance and one millisecond for clock granularity. */
		uint64_t elapsed=caps->monotonic_after_ns-began;
		uint64_t span=(uint32_t)(frozen-before) + (d->anchor-frozen);
		if (!rc && (elapsed>=CLOCK_TIMEOUT_NS || span>elapsed*606/10000+60000))
			rc=-EPROTO;
	}
	if (rc) {
		struct spf_processed_terminal ignored={0};
		int clean=restore(d,&ignored);
		return clean ? clean : rc;
	}
	caps->anchor_flags=SPF_PROC_MONOTONIC; caps->anchor_sample=d->anchor;
	caps->counter_epoch=d->anchor ? d->anchor : 1;
	caps->rx_mask=1; caps->rate_hz=SPF_PROC_RATE; caps->readers=d->readers;
	for (unsigned i=0; i<SPF_PROC_READERS; i++) {
		if (!(caps->readers & (1U<<i))) continue;
		caps->metrics[i] = SPF_PROC_CFO | SPF_PROC_LOCK | SPF_PROC_QUALITY;
		if (d->extended)
			caps->metrics[i] |= SPF_PROC_PERIOD | SPF_PROC_MISSES | SPF_PROC_SLIP;
	}
	memcpy(caps->plan_sha256,p->digest,sizeof(caps->plan_sha256));
	return 0;
}
static int recall(void *opaque, unsigned index, struct spf_scan_radio_receipt *receipt)
{
	struct device *d=opaque;
	int rc=snapshot(d);
	if (!rc) rc=spf_scan_radio_recall_bank(&d->radio,index,d->anchor,receipt);
	if (!rc) { d->anchor=receipt->counter_after; d->snapshot_time=now_ns(); }
	return rc;
}
static int finish_window(struct device *d, int acquisition_error)
{
	/* Extended capture seals autonomously. Lowering ARM before FROZEN
	 * cancels the final FFT/decision of an otherwise complete exposure.
	 * Legacy BIT1 has no native deadline and always needs software STOP. */
	if (!acquisition_error && d->extended) {
		uint64_t deadline = now_ns() + SCN1_DRAIN_TIMEOUT_NS;
		while ((read_reg(d,8) & 3U) != 2U) {
			if (now_ns() >= deadline) {
				acquisition_error = -ETIMEDOUT;
				break;
			}
			pause_us(50);
		}
	}
	int rc = handshake(d,false);
	return rc ? rc : acquisition_error;
}

static int capture(void *opaque, const struct spf_processed_target *t, uint64_t earliest,
		   struct spf_processed_batch *batch)
{
	struct device *d=opaque;
	int rc=wait_counter(d,earliest);
	if (!rc && d->extended) {
		uint32_t mode=t->side ? 2+t->side : t->readers==SPF_PROC_READER(SPF_PROC_XYZ) ? 1 : 2;
		write_reg(d,0x40,mode); write_reg(d,0x44,t->dwell_samples);
		if (read_reg(d,0x40)!=mode || read_reg(d,0x44)!=t->dwell_samples) rc=-EREMOTEIO;
	}
	if (!rc) rc=handshake(d,true);
	if (rc) return rc;
	rc=snapshot(d);
	if (!rc && d->anchor>UINT64_MAX-t->dwell_samples) rc=-EOVERFLOW;
	if (!rc) rc=wait_counter(d,d->anchor+t->dwell_samples);
	int window_error=finish_window(d,rc);
	/* A failed abort/handshake cannot provide a trusted frozen table. */
	if (d->active) return window_error ? window_error : -EIO;
	uint32_t status=read_reg(d,8), rows=read_reg(d,12);
	uint32_t capacity=d->extended ? EXTENDED_ROWS : LEGACY_ROWS;
	if ((status&3)!=2 || rows>capacity || (!!(status&4) != (rows==capacity))) return -EPROTO;
	batch->arm=frozen_time(d,0x20); batch->covered_end=frozen_time(d,0x28);
	if (batch->arm<earliest || batch->arm>batch->covered_end ||
	    batch->arm>UINT64_MAX-t->dwell_samples) return -EPROTO;
	rc=snapshot(d);
	if (rc || d->anchor<batch->covered_end) return rc ? rc : -EPROTO;
	batch->flags=SPF_PROC_ARMED;
	if (window_error) batch->flags |= SPF_PROC_PARTIAL | SPF_PROC_UNKNOWN_LOSS;
	if (status&4) batch->flags |= SPF_PROC_FULL | SPF_PROC_UNKNOWN_LOSS;
	if (read_reg(d,0x34)) batch->flags |= SPF_PROC_PARTIAL;
	batch->stop=(status&4) ? d->anchor : batch->covered_end;
	batch->dropped=read_reg(d,16);
	uint64_t upper=batch->arm+t->dwell_samples;
	if (upper>batch->covered_end) upper=batch->covered_end;
	unsigned words=d->extended ? 32 : 16, base=d->extended ? 0x4000 : 0x1000;
	for (unsigned i=0;i<rows;i++) {
		uint32_t w[32]={0};
		for (unsigned k=0;k<words;k++) w[k]=read_reg(d,base+4*(i*words+k));
		for (enum spf_processed_kind kind=SPF_PROC_XYZ; kind<=SPF_PROC_EDGE; kind++) {
			if (!(t->readers & SPF_PROC_READER(kind))) continue;
			rc=spf_processed_detector_row(d->extended,batch,kind,t->side==1,w,upper);
			if (rc) return rc;
		}
	}
	return window_error;
}
static struct spf_processed_backend backend(struct device *dev)
{
	return (struct spf_processed_backend){.context=dev,.readers=dev->readers,.admit=admit,
		.start=start,.recall=recall,.capture=capture,.restore=restore};
}
int spf_processed_device_lock(const struct iio_context *ctx)
{
	int fd=open("/run/lock/bit-rx.lock",O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
	if (fd<0) return -errno;
	if (flock(fd,LOCK_EX|LOCK_NB)<0) {
		int rc=errno==EWOULDBLOCK ? -EBUSY : -errno;
		close(fd); return rc;
	}
	struct device d;
	int rc=probe(&d,ctx);
	if (!rc) {
		const struct iio_device *adc=iio_context_find_device(ctx,"cf-ad9361-lpc");
		bool rx_buffer=false;
		rc=iio_device_buffer_attr_read_bool(adc,"enable",&rx_buffer);
		if (!rc && (rx_buffer || read_reg(&d,4) || (read_reg(&d,8)&1))) rc=-EBUSY;
	}
	disconnect(&d);
	if (rc) { close(fd); return rc; }
	return fd;
}
int spf_processed_device_geometry(const struct iio_context *ctx, uint8_t *wire)
{
	struct device d;
	int rc=probe(&d,ctx);
	if (!rc) rc=spf_processed_geometry(wire,d.extended ? SCN1_MAGIC : BIT1_MAGIC,
		read_reg(&d,0x30),IIOD_PROCESSED_SCAN_ENGINEERING,d.readers,
		d.extended ? IIOD_SCN1_CHANNEL_MASK : 2);
	disconnect(&d);
	return rc;
}
int spf_processed_device_caps(const struct iio_context *ctx, uint8_t *wire)
{
	struct device d;
	int rc=probe(&d,ctx);
	if (!rc) rc=spf_processed_discover(wire,SPF_PROC_DISCOVERY_BYTES,d.readers);
	disconnect(&d);
	return rc;
}
int spf_processed_device_request(const struct iio_context *ctx, const uint8_t *req, size_t n,
				 bool check_only, uint8_t **out, size_t *size)
{
	if (pthread_mutex_trylock(&owner)) return -EBUSY;
	struct device d;
	int rc=probe(&d,ctx);
	if (!rc) {
		struct spf_processed_backend b=backend(&d);
		if (check_only) {
			struct spf_processed_plan p;
			rc=spf_processed_plan_decode(&p,req,n);
			if (!rc) rc=spf_processed_check(&b,&p);
		} else rc=spf_processed_run(&b,req,n,out,size);
	}
	disconnect(&d);
	pthread_mutex_unlock(&owner);
	return rc;
}
