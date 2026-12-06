/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_SCAN_POLICY_H
#define SPF_SCAN_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#define SPF_SCAN_TARGETS 8U
#define SPF_SCAN_POSITION_TARGETS 24U
#define SPF_SCAN_LOGICAL_TARGETS 48U
#define SPF_SCAN_MAX_VISITS 16384U
#define SPF_SCAN_ACK_CAPACITY 64U
#define SPF_SCAN_WEIGHT_ONE 65536U
#define SPF_SCAN_PROTOCOL_VERSION UINT16_C(1)
#define SPF_SCAN_RUNTIME_RATE_VERSION UINT16_C(2)
#define SPF_SCAN_RANDOM_DWELL_VERSION UINT16_C(3)
#define SPF_SCAN_FIXED_DWELL_VERSION UINT16_C(4)
#define SPF_SCAN_CONTINUOUS_ORDERED_VERSION UINT16_C(5)
#define SPF_SCAN_POSITION_VERSION UINT16_C(6)
#define SPF_SCAN_VARIABLE_VERSION UINT16_C(7)
#define SPF_SCAN_TARGET_DWELL_VERSION UINT16_C(8)
#define SPF_SCAN_MIN_TARGET_DWELL_MS 20U
#define SPF_SCAN_MAX_TARGET_DWELL_MS 100U
#define SPF_SCAN_CONTINUOUS_HISTORY 128U

static inline bool spf_scan_uses_variable_bank(uint16_t version)
{
	return version == SPF_SCAN_VARIABLE_VERSION || version == SPF_SCAN_TARGET_DWELL_VERSION;
}

static inline bool spf_scan_uses_bank(uint16_t version)
{
	return version == SPF_SCAN_POSITION_VERSION || spf_scan_uses_variable_bank(version);
}

static inline unsigned spf_scan_target_capacity(uint16_t version)
{
	if (spf_scan_uses_variable_bank(version))
		return SPF_SCAN_LOGICAL_TARGETS;
	return version == SPF_SCAN_POSITION_VERSION ? SPF_SCAN_POSITION_TARGETS : SPF_SCAN_TARGETS;
}

static inline bool spf_scan_is_continuous(uint16_t version)
{
	return version == SPF_SCAN_CONTINUOUS_ORDERED_VERSION ||
		spf_scan_uses_bank(version);
}

/* Policy is transport-independent. One session mutex must serialize its API.
 * All times are uint64 source-clock ticks, never host timestamps or doubles.
 * Allocate once at setup; no allocation or IO occurs at a dwell boundary. */
struct spf_scan_policy;

struct spf_scan_policy_config {
	uint64_t session, generation, seed;
	uint16_t protocol_version;
	uint32_t source_rate_hz, targets, duration_ms, dwell_ms;
	uint32_t transition_budget_ms, maximum_revisit_ms;
	uint32_t feedback_age_ms, application_delay_ms, decay_ms;
	uint32_t target_dwell_ms[SPF_SCAN_LOGICAL_TARGETS];
	uint32_t maximum_boost, baseline[SPF_SCAN_LOGICAL_TARGETS];
	uint8_t analysis_digest[32];
};

enum spf_scan_outcome { SPF_SCAN_UNKNOWN, SPF_SCAN_ACTIVE, SPF_SCAN_QUIET };
enum spf_scan_feedback_result {
	SPF_SCAN_ACCEPTED, SPF_SCAN_DUPLICATE, SPF_SCAN_EXPIRED,
	SPF_SCAN_WRONG_SESSION, SPF_SCAN_REJECTED, SPF_SCAN_SUPERSEDED,
	SPF_SCAN_MAILBOX_FULL, SPF_SCAN_APPLIED, SPF_SCAN_CANCELLED
};

struct spf_scan_feedback {
	uint64_t session, generation, sequence, visit, valid_start, valid_end;
	uint32_t target, outcome;
	uint8_t analysis_digest[32];
};

struct spf_scan_ack {
	uint64_t sequence, source_visit, first_visit;
	uint64_t received_counter, application_counter;
	uint32_t target, result, old_boost, new_boost;
};

struct spf_scan_choice {
	uint64_t visit, selection_counter;
	uint32_t target, effective_weight, dwell_ms;
	uint64_t eligible_mask;
	bool deadline_forced;
};

int spf_scan_policy_validate(const struct spf_scan_policy_config *config);
int spf_scan_policy_create(struct spf_scan_policy **out,
	const struct spf_scan_policy_config *config, uint64_t start_counter);
void spf_scan_policy_destroy(struct spf_scan_policy *policy);
/* A successful select must be followed by commit or stop, never another select.
 * commit records actual post-settling start; -ENODATA means the final dwell
 * no longer fits and must be followed by stop. Backward time is -ETIME. */
int spf_scan_policy_select(struct spf_scan_policy *policy, uint64_t now,
	struct spf_scan_choice *choice);
int spf_scan_policy_commit(struct spf_scan_policy *policy, uint64_t valid_start);
int spf_scan_policy_finish_visit(struct spf_scan_policy *policy, uint64_t visit,
	bool intact);
enum spf_scan_feedback_result spf_scan_policy_feedback(
	struct spf_scan_policy *policy, const struct spf_scan_feedback *feedback,
	uint64_t received_counter);
/* One terminal acknowledgement for every accepted feedback, including
 * supersession/cancellation. Admission reserves space so none can be lost. */
int spf_scan_policy_take_ack(struct spf_scan_policy *policy,
	struct spf_scan_ack *ack);
void spf_scan_policy_stop(struct spf_scan_policy *policy, uint64_t now);

#endif
