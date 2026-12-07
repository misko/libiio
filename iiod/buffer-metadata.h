/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef __IIOD_BUFFER_METADATA_H__
#define __IIOD_BUFFER_METADATA_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "spf-scan-session.h"

struct iio_buffer;
struct iio_buffer_block;
struct iio_device;
struct iio_context;

struct iiod_buffer_burst_plan {
	uint64_t requested_iq_bytes;
	uint64_t ring_capacity_iq_bytes;
	uint64_t ring_capture_frames;
	uint32_t ring_flags;
	size_t metadata_capacity;
	/* Optional finite-burst proof. Invoked for every saved record only after
	 * all requested IQ is captured and DMA is closed, before any IQ is sent.
	 * The hook must not retain an acquisition context. Any failure discards
	 * the complete cache. Existing providers leave this NULL. */
	int (*seal_metadata)(void *metadata, size_t metadata_bytes);
	/* Optional, session-opted-in, nonblocking metadata-only drain. The provider
	 * must reject active capture with -EBUSY, return -EAGAIN for pending work,
	 * and -ENODATA after its final record. No IQ acquisition or buffer ownership
	 * passes through this hook. Check capacity before consuming a result.
	 * Zero-initialized by iiOD; existing providers need not implement a hook. */
	ssize_t (*drain_metadata)(void *provider_context,
			void *metadata, size_t metadata_capacity);
	/* Explicit opt-in. Called only on the owning buffer connection. */
	int (*submit_feedback)(void *provider_context, const void *feedback, size_t bytes);
};

struct iiod_buffer_metadata_frame_info {
	uint64_t first_sample_sequence;
	uint64_t frame_end;
	uint64_t missing_samples_before;
};

/*
 * Firmware may replace the default implementation at build time. Requests and
 * records are deliberately opaque to iiOD: the provider alone owns their
 * schemas and the record's exact association with the IIO buffer passed here.
 * The request is nonempty and no larger than
 * IIO_BUFFER_METADATA_REQUEST_MAX. It is valid only for the duration of open;
 * a provider that retains it must copy it.
 */
int iiod_buffer_metadata_open(const struct iio_device *dev,
		size_t samples_count, const uint32_t *mask, size_t words,
		size_t scan_bytes,
		const void *request, size_t request_bytes,
		void **provider_context, size_t *extra_samples,
		struct iiod_buffer_burst_plan *burst_plan);
int iiod_buffer_metadata_buffer_opened(void *provider_context,
		unsigned int kernel_buffers_count);
int iiod_buffer_metadata_before_refill(void *provider_context);
int iiod_buffer_metadata_after_refill(void *provider_context);
/* A finite DDR ring calls this with true only after its strict admitted prefix
 * is committed. Providers may then encode source gaps instead of rejecting the
 * remaining pressure-limited stream; sealed bursts remain strict throughout.
 */
void iiod_buffer_metadata_ring_prefix_complete(void *provider_context,
	bool complete);
void iiod_buffer_metadata_close(void *provider_context);
ssize_t iiod_buffer_metadata_get(void *provider_context,
		const struct iio_device *dev, const struct iio_buffer *buffer,
		size_t raw_bytes, void *metadata, size_t metadata_capacity,
		size_t *iq_offset, size_t *iq_bytes);
/* Provider-specific session status. Return -ENODATA when the active metadata
 * request has no provider status, preserving the existing DDR status path. */
ssize_t iiod_buffer_metadata_status(void *provider_context,
		void *status, size_t status_capacity);
/* Cancel only the provider-owned finite session while retaining the open iiOD
 * buffer.  This lets the client read a terminal provider receipt before CLOSE.
 * Providers without an independently cancellable session return -ENODATA. */
int iiod_buffer_metadata_cancel(void *provider_context);
int iiod_buffer_metadata_feedback(void *provider_context, const void *feedback, size_t bytes);
/* A provider returns -ESTALE when a valid IQ block has fallen outside its
 * retained observation window.  Preserve-backlog treats that as terminal;
 * drop-backlog may retire the uncovered block and continue with fresh data.
 */
/* Describe and, when backlog eviction requires it, rebase one provider-owned
 * exact-gap record. These hooks keep metadata parsing out of the transport. */
int iiod_buffer_metadata_describe_frame(void *provider_context,
		const void *metadata, size_t metadata_bytes,
		struct iiod_buffer_metadata_frame_info *info);
int iiod_buffer_metadata_rebase_frame(void *provider_context,
		void *metadata, size_t metadata_bytes,
		uint64_t previous_frame_end);

/* Feature-103 scan hooks. The scan provider retains each accepted DMA block
 * until all visit slices that reference it are sent or explicitly cancelled. */
bool iiod_buffer_metadata_scan_enabled(void *provider_context);
int iiod_buffer_metadata_scan_start(void *provider_context);
int iiod_buffer_metadata_scan_feed(void *provider_context,
		struct iio_buffer_block *block, size_t raw_bytes);
int iiod_buffer_metadata_scan_take(void *provider_context,
		struct spf_scan_session_output *output);
int iiod_buffer_metadata_scan_complete(void *provider_context, uint64_t visit);
int iiod_buffer_metadata_scan_abort(void *provider_context, uint64_t visit,
		int transport_error);
enum spf_scan_feedback_result iiod_buffer_metadata_scan_feedback(
		void *provider_context, const struct spf_scan_feedback *feedback);
int iiod_buffer_metadata_scan_take_ack(void *provider_context,
		struct spf_scan_ack *ack);
int iiod_buffer_metadata_scan_terminal(void *provider_context,
		struct spf_scan_terminal *terminal);
int iiod_buffer_metadata_scan_cancel(void *provider_context);
int iiod_buffer_metadata_scan_fail(void *provider_context, int error);
int iiod_buffer_metadata_scan_diagnostics(void *provider_context,
	uint64_t session, uint64_t generation, char *output, size_t capacity);
int iiod_buffer_metadata_scan_capabilities(const struct iio_context *ctx,
	void *wire, size_t bytes, uint16_t version);
int iiod_buffer_metadata_scan_time(void *provider_context,
		const struct spf_scan_time_query *query, struct spf_scan_time *result);
int iiod_buffer_metadata_scan_control(void *, const struct spf_scan_control *,
		bool stop, struct spf_scan_status *);

#endif
