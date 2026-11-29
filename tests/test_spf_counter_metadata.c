/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "spf-counter-metadata.h"
#include "adi-rx-counter.h"
#include "spf-tandem-session.h"
#include <spf_gain_sampler.h>
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <iio.h>

static const uint8_t request[32] = {
    0x53, 0x50, 0x46, 0x43, 1, 0, 32, 0, 7, 0, 0, 0, 3, 0, 0, 0,
    0x00, 0x87, 0x93, 0x03, 4, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0}; /* 60 MHz, four complex samples */
static uint8_t raw[24] = {0xfe, 0xff, 0xff, 0xff, 1, 0, 0, 0, 1, 0, 2, 0,
			  3,	0,    4,    0,	  5, 0, 6, 0, 7, 0, 8, 0};
static int opens, closes, acquisitions, reject_acquire;
static uint32_t expected_samples = 4;
static int dma_status_reads, dma_status_error;
static uint32_t dma_status;
int __wrap_open(const char *path, int flags, ...)
{
	(void)flags;
	assert(!strcmp(path, "/dev/tandem-agc-events"));
	++opens;
	return 97;
}
int __wrap_close(int fd)
{
	assert(fd == 97);
	++closes;
	return 0;
}
int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list args;
	const struct adi_rx_counter_request *lease;
	assert(fd == 97 && cmd == ADI_RX_COUNTER_IOC_ACQUIRE);
	va_start(args, cmd);
	lease = va_arg(args, const struct adi_rx_counter_request *);
	va_end(args);
	assert(lease->magic == ADI_RX_COUNTER_MAGIC && lease->scan_mask == 3);
	assert(lease->sample_rate_hz == 60000000 &&
	       lease->samples_per_channel == expected_samples);
	++acquisitions;
	if (reject_acquire) {
		errno = EOPNOTSUPP;
		return -1;
	}
	return 0;
}
const char *__wrap_iio_device_get_name(const struct iio_device *dev)
{
	(void)dev;
	return "cf-ad9361-lpc";
}
void *__wrap_iio_buffer_start(const struct iio_buffer *buffer)
{
	(void)buffer;
	return raw;
}
int __wrap_iio_device_reg_read(const struct iio_device *dev, uint32_t address,
				uint32_t *value)
{
	assert(dev == (struct iio_device *)(uintptr_t)1);
	assert(address == UINT32_C(0x80000088) && value);
	++dma_status_reads;
	if (dma_status_error)
		return dma_status_error;
	*value = dma_status;
	return 0;
}
int __wrap_spf_tandem_session_acquire(struct spf_tandem_session *session)
{
	(void)session;
	assert(!"counter capture acquired paired tandem");
	return -EIO;
}
bool __wrap_spf_gain_sampler_start(spf_gain_sampler_t *sampler, uint32_t interval)
{
	(void)sampler;
	(void)interval;
	assert(!"counter capture started paired sampler");
	return false;
}

int main(int argc, char **argv)
{
	uint8_t frame[80], mutated[80];
	uint8_t burst[64] = {0};
	struct spf_counter_request decoded;
	struct iiod_buffer_metadata_frame_info info;
	struct iiod_buffer_burst_plan plan;
	struct iio_device *dev = (struct iio_device *)(uintptr_t)1;
	struct iio_buffer *buffer = (struct iio_buffer *)(uintptr_t)2;
	void *ctx = NULL;
	size_t extra = 0, offset, iqbytes;
	uint32_t mask = 3;
	unsigned i;
	assert(spf_counter_request_decode(request, 32, 4, 3, &decoded) == 0);
	assert(spf_counter_request_decode(request, 31, 4, 3, &decoded) == -EINVAL);
	assert(spf_counter_request_decode(request, 32, 4, 12, &decoded) == -EINVAL);
	assert(spf_counter_request_decode(request, 32, 3, 3, &decoded) == -EINVAL);
	assert(spf_counter_frame_build(frame, 80, 1, 0, UINT64_C(0x1fffffffe), 0, 4, 60000000) ==
	       80);
	assert(spf_counter_frame_describe(frame, 80, &info) == 0);
	assert(info.frame_end == UINT64_C(0x200000002));
	for (i = 0; i < 80; ++i) {
		memcpy(mutated, frame, 80);
		mutated[i] ^= 1;
		assert(spf_counter_frame_describe(mutated, 80, &info) < 0);
	}
	assert(spf_counter_frame_build(frame, 80, 1, 0, UINT64_MAX - 2, 0, 4, 60000000) < 0);
	assert(spf_counter_frame_rebase(frame, 80, UINT64_C(0x1fffffff8)) == 0);
	assert(spf_counter_frame_describe(frame, 80, &info) == 0 &&
	       info.missing_samples_before == 6);
	assert(spf_counter_frame_rebase(frame, 80, UINT64_C(0x200000002)) == -ERANGE);
	if (argc > 1) {
		FILE *out = fopen(argv[1], "wb");
		assert(out);
		assert(fwrite(frame, 1, 80, out) == 80);
		assert(fclose(out) == 0);
	}
	/* Execute the actual provider dispatch/lifecycle. No RX1 device exists. */
	assert(iiod_buffer_metadata_open(dev, 4, &mask, 1, 4, request, 32, &ctx, &extra, &plan) ==
	       0);
	assert(ctx && extra == 2 && opens == 1 && acquisitions == 1);
	assert(iiod_buffer_metadata_buffer_opened(ctx, 50) == 0);
	assert(iiod_buffer_metadata_before_refill(ctx) == 0);
	assert(iiod_buffer_metadata_after_refill(ctx) == 0);
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 23, frame, 80, &offset, &iqbytes) ==
	       -EIO);
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 24, frame, 79, &offset, &iqbytes) ==
	       -ENOSPC);
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 24, frame, 80, &offset, &iqbytes) == 80);
	assert(offset == 8 && iqbytes == 16 && raw[offset] == 1 && raw[offset + 14] == 8);
	assert(iiod_buffer_metadata_describe_frame(ctx, frame, 80, &info) == 0);
	assert(info.first_sample_sequence == UINT64_C(0x1fffffffc));
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 24, frame, 80, &offset, &iqbytes) ==
	       -ERANGE);
	/* Nine samples later: five missing, deliberately not a frame multiple. */
	raw[0] = 7;
	raw[1] = raw[2] = raw[3] = 0;
	raw[4] = 2;
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 24, frame, 80, &offset, &iqbytes) == 80);
	assert(iiod_buffer_metadata_describe_frame(ctx, frame, 80, &info) == 0 &&
	       info.missing_samples_before == 5);
	assert(iiod_buffer_metadata_rebase_frame(ctx, frame, 80, UINT64_C(0x1fffffffc)) == 0);
	assert(iiod_buffer_metadata_describe_frame(ctx, frame, 80, &info) == 0 &&
	       info.missing_samples_before == 9);
	iiod_buffer_metadata_close(ctx);
	assert(closes == 1);
	assert(dma_status_reads == 0); /* Frozen streaming SPFC1 never reads the latch. */
	reject_acquire = 1;
	ctx = NULL;
	assert(iiod_buffer_metadata_open(dev, 4, &mask, 1, 4, request, 32, &ctx, &extra, &plan) ==
	       -EOPNOTSUPP);
	assert(!ctx && closes == 2);
	mask = 12;
	assert(iiod_buffer_metadata_open(dev, 4, &mask, 1, 4, request, 32, &ctx, &extra, &plan) ==
	       -EINVAL);
	assert(opens == 2 && acquisitions == 2);
	/* Opt-in SPFC1 + SFRB1: physical RX0, two exact 25 ms frames at 60 MS/s.
	 * The existing kernel lease is still the sole hardware owner. */
	memcpy(burst, request, 32);
	burst[20] = 0x60; burst[21] = 0xe3; burst[22] = 0x16; /* 1,500,000 */
	memcpy(burst + 32, "SFRB\1\0\40\0\1\0\0\0", 12);
	burst[48] = 0x00; burst[49] = 0x1b; burst[50] = 0xb7; /* 12,000,000 */
	mask = 3;
	reject_acquire = 0;
	expected_samples = 1500000;
	assert(iiod_buffer_metadata_open(dev, expected_samples, &mask, 1, 4,
		burst, 64, &ctx, &extra, &plan) == 0);
	assert(ctx && extra == 2 && plan.requested_iq_bytes == 12000000 &&
	       plan.metadata_capacity == 80 && plan.seal_metadata);
	/* Exercise the actual burst provider. It inspects only the raw prefix;
	 * the large raw_bytes reports the frame geometry without an IQ allocation. */
	dma_status = UINT32_C(1) << 2;
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == -EOVERFLOW);
	assert(dma_status_reads == 1 && dma_status == (UINT32_C(1) << 2));
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == -EOVERFLOW);
	assert(dma_status_reads == 2); /* The sticky latch was not cleared. */
	dma_status = 0;
	dma_status_error = -EACCES;
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == -EIO);
	assert(dma_status_reads == 3);
	dma_status_error = 0;
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == 80);
	assert(dma_status_reads == 4 && offset == 8 && iqbytes == 6000000);
	assert(iiod_buffer_metadata_describe_frame(ctx, frame, 80, &info) == 0 &&
	       info.first_sample_sequence == UINT64_C(0x200000005) &&
	       info.missing_samples_before == 0);
	/* A final refill can be counter-adjacent and still have a DMA overflow.
	 * Rejection must not commit the prefix or turn it into a sealed frame. */
	for (i = 0; i < 8; ++i)
		raw[i] = (uint8_t)((info.frame_end + 2) >> (8 * i));
	dma_status = UINT32_C(1) << 2;
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == -EOVERFLOW);
	assert(dma_status_reads == 5);
	dma_status = UINT32_C(1) << 1; /* Other status bits are not ADI_DMA_OVF. */
	assert(iiod_buffer_metadata_get(ctx, dev, buffer, 6000008, frame, 80,
		&offset, &iqbytes) == 80);
	assert(dma_status_reads == 6);
	assert(iiod_buffer_metadata_describe_frame(ctx, frame, 80, &info) == 0 &&
	       info.missing_samples_before == 0);
	assert(plan.seal_metadata(frame, 80) == 0);
	assert(spf_counter_frame_build(frame, 80, 1, 0, 100, 0, expected_samples,
		60000000) == 80);
	assert(!(spf_counter_read32(frame + 12) & SPF_COUNTER_FLAG_DDR_SEALED));
	assert(plan.seal_metadata(frame, 80) == 0);
	assert(spf_counter_read32(frame + 12) & SPF_COUNTER_FLAG_DDR_SEALED);
	assert(spf_counter_frame_describe(frame, 80, &info) == 0);
	assert(spf_counter_frame_rebase(frame, 80, 90) == -EINVAL);
	assert(spf_counter_frame_rebase(frame, 80, 100) == 0);
	assert(spf_counter_read32(frame + 12) & SPF_COUNTER_FLAG_DDR_SEALED);
	frame[16] ^= 1;
	assert(plan.seal_metadata(frame, 80) == -EBADMSG);
	assert(spf_counter_frame_build(frame, 80, 1, 1, 1500102, 2,
		expected_samples, 60000000) == 80);
	assert(plan.seal_metadata(frame, 80) == -EOVERFLOW);
	assert(!(spf_counter_read32(frame + 12) & SPF_COUNTER_FLAG_DDR_SEALED));
	iiod_buffer_metadata_close(ctx);
	ctx = NULL;
	assert(opens == 3 && acquisitions == 3 && closes == 3);
	/* All malformed extensions fail before acquiring a lease. */
	burst[48] = 1; /* nonintegral requested IQ size */
	assert(iiod_buffer_metadata_open(dev, expected_samples, &mask, 1, 4,
		burst, 64, &ctx, &extra, &plan) == -EINVAL);
	burst[48] = 0;
	burst[32] = 'R'; /* ring/unknown extension */
	assert(iiod_buffer_metadata_open(dev, expected_samples, &mask, 1, 4,
		burst, 64, &ctx, &extra, &plan) == -EPROTONOSUPPORT);
	burst[32] = 'S';
	assert(iiod_buffer_metadata_open(dev, expected_samples, &mask, 1, 4,
		burst, 63, &ctx, &extra, &plan) == -EINVAL);
	assert(iiod_buffer_metadata_open(dev, expected_samples, &mask, 1, 4,
		burst, 33, &ctx, &extra, &plan) == -EINVAL);
	memcpy(burst, request, 32); /* 4 samples at 60 MS/s is too short for DDR */
	assert(iiod_buffer_metadata_open(dev, 4, &mask, 1, 4,
		burst, 64, &ctx, &extra, &plan) == -EOPNOTSUPP);
	assert(!ctx && opens == 3 && acquisitions == 3 && closes == 3);
	assert(dma_status_reads == 6);
	puts("PASS: counter wire, provider dispatch, prefix, exact gaps, burst DMA overflow latch and cleanup");
	return 0;
}
