/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_RESULTS_H
#define SPF_PROCESSED_RESULTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Offline ABI for an RX1, 60 MS/s processed-results producer. */
enum spf_processed_kind {
	SPF_PROC_CAPS = 1, SPF_PROC_VISIT, SPF_PROC_XYZ, SPF_PROC_CODE5,
	SPF_PROC_D24, SPF_PROC_EDGE, SPF_PROC_TERMINAL
};
#define SPF_PROC_READERS 4U
#define SPF_PROC_READER(kind) (1U << ((kind) - SPF_PROC_XYZ))
#define SPF_PROC_RATE 60000000U
#define SPF_PROC_NOMINAL_PERIOD 80000U
#define SPF_PROC_CAP_BYTES 156U
#define SPF_PROC_VISIT_BYTES 148U
#define SPF_PROC_XYZ_BYTES 156U
#define SPF_PROC_ID_BYTES 116U
#define SPF_PROC_EDGE_BYTES 128U
#define SPF_PROC_TERMINAL_BYTES 92U
#define SPF_PROC_MAX_BYTES 156U

enum spf_processed_metric {
	SPF_PROC_CFO = 1, SPF_PROC_POWER = 2, SPF_PROC_SNR = 4, SPF_PROC_PERIOD = 8,
	SPF_PROC_MISSES = 16, SPF_PROC_SLIP = 32, SPF_PROC_LOCK = 64, SPF_PROC_QUALITY = 128
};
enum spf_processed_anchor {
	SPF_PROC_MONOTONIC = 1, SPF_PROC_UTC = 2
};
enum spf_processed_visit_flag {
	SPF_PROC_TUNED = 1, SPF_PROC_ARMED = 2, SPF_PROC_FULL = 4,
	SPF_PROC_PARTIAL = 8, SPF_PROC_UNKNOWN_LOSS = 16
};
enum spf_processed_lock {
	SPF_PROC_LOCKED = 1, SPF_PROC_NEW_LOCK = 2
};
enum spf_processed_id_check {
	SPF_PROC_MARKER_CONFIRMED = 1, SPF_PROC_REPEAT_CONFIRMED = 2
};
struct spf_processed_caps {
	uint8_t boot_id[16], plan_sha256[32];
	uint64_t counter_epoch;
	uint32_t rate_hz, rx_mask, readers, metrics[SPF_PROC_READERS];
	uint32_t anchor_flags;
	uint64_t anchor_sample, monotonic_before_ns, monotonic_after_ns;
	uint64_t utc_ns, utc_uncertainty_ns;
};
struct spf_processed_visit {
	uint32_t target_index, channel, reader_mask, flags;
	uint64_t requested_if_hz, actual_if_hz;
	uint64_t load_before, load_after, recall_before, recall_after;
	uint64_t arm, covered_end, stop;
	uint32_t guard_samples, dwell_samples, records, dropped;
	int32_t error;
};
struct spf_processed_observation {
	uint32_t index, metrics;
	uint64_t first, end, event; /* half-open observed support; event within it */
	int32_t cfo_hz, power_mdbfs, snr_mdb, slip_samples;
	uint64_t period_q16; /* native samples/slot */
	uint32_t missed_slots, lock_flags, quality;
	union {
		struct { uint64_t value[3], mask[3]; } xyz;
		struct { uint16_t value, mask, contributing_frames, checks; } id;
		struct { uint64_t phase_q16; uint32_t rank, confirmation, margin_ppm; } edge;
	} fields;
};
struct spf_processed_terminal {
	uint64_t visits, records, dropped, full_visits;
	uint64_t final_counter, restore_before, restore_after;
	int32_t error;
	bool restored;
};
struct spf_processed_record {
	enum spf_processed_kind kind;
	uint64_t session, generation, visit;
	union {
		struct spf_processed_caps caps;
		struct spf_processed_visit summary;
		struct spf_processed_observation observation;
		struct spf_processed_terminal terminal;
	} payload;
};

size_t spf_processed_size(enum spf_processed_kind kind);
int spf_processed_encode(const struct spf_processed_record *record, void *wire, size_t capacity);
int spf_processed_decode(struct spf_processed_record *record, const void *wire, size_t bytes);

/* Verify one ordered session: CAPS, then each finalized VISIT and its rows. */
struct spf_processed_verifier {
	bool started, have_visit, ended;
	uint64_t session, generation, visit, last_boundary, covered_from, covered_until;
	uint32_t readers, metrics[SPF_PROC_READERS], visit_readers, expected, seen;
	uint64_t visits, records, dropped, full_visits;
};
int spf_processed_consume(struct spf_processed_verifier *state,
			  const struct spf_processed_record *record);
int spf_processed_finish(const struct spf_processed_verifier *state);

#endif
