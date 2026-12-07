/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_SCAN_H
#define SPF_PROCESSED_SCAN_H
#include "spf-processed-results.h"
#include "spf-scan-radio.h"

#define SPF_PROC_TARGETS 48U
#define SPF_PROC_MAX_VISITS 256U
#define SPF_PROC_SPOOL_BYTES 4194304U
#define SPF_PROC_DISCOVERY_BYTES 32U
#define SPF_PROC_GEOMETRY_BYTES 40U
#define SPF_PROC_PLAN_HEADER_BYTES 72U
#define SPF_PROC_TARGET_BYTES 44U
#define SPF_PROC_MAX_REQUEST (SPF_PROC_PLAN_HEADER_BYTES + SPF_PROC_TARGETS * SPF_PROC_TARGET_BYTES + 4)
#define SPF_PROC_MIN_WINDOW 1200000U
#define SPF_PROC_MAX_WINDOW 6000000U
#define SPF_PROC_MAX_ROWS 192U

struct spf_processed_target {
	uint32_t channel, readers, dwell_samples, side;
	struct spf_scan_radio_profile profile;
};
struct spf_processed_plan {
	uint64_t session, generation;
	uint32_t count, sweeps, spool_bytes, guard;
	uint8_t digest[32];
	struct spf_processed_target targets[SPF_PROC_TARGETS];
};
struct spf_processed_batch {
	uint64_t arm, covered_end, stop;
	uint32_t flags, dropped, count;
	struct spf_processed_record rows[SPF_PROC_MAX_ROWS];
};
struct spf_processed_backend {
	void *context;
	uint32_t readers;
	int (*admit)(void *, const struct spf_processed_target *);
	int (*start)(void *, const struct spf_processed_plan *, struct spf_processed_caps *);
	int (*recall)(void *, unsigned, struct spf_scan_radio_receipt *);
	int (*capture)(void *, const struct spf_processed_target *, uint64_t min_arm,
		       struct spf_processed_batch *);
	int (*restore)(void *, struct spf_processed_terminal *);
};
int spf_processed_geometry(void *wire, uint32_t recorder, uint32_t format, bool engineering,
			   uint32_t readers, uint32_t channels);
int spf_processed_discover(void *wire, size_t n, uint32_t readers);
int spf_processed_plan_decode(struct spf_processed_plan *plan, const void *wire, size_t n);
int spf_processed_check(struct spf_processed_backend *, const struct spf_processed_plan *);
int spf_processed_run(struct spf_processed_backend *b, const void *request, size_t n,
		      uint8_t **output, size_t *bytes);
#endif
