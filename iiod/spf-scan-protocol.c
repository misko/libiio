/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spf-scan-protocol.h"
#include "spf-scan-rate.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define MAGIC_CAPS UINT32_C(0x50435053)
#define MAGIC_SETUP UINT32_C(0x51535053)
#define MAGIC_VISIT UINT32_C(0x52565053)
#define MAGIC_FEEDBACK UINT32_C(0x42465053)
#define MAGIC_ACK UINT32_C(0x41465053)
#define MAGIC_TERMINAL UINT32_C(0x54465053)

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
		(uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t get64(const uint8_t *p)
{
	return get32(p) | (uint64_t)get32(p + 4) << 32;
}

static void put16(uint8_t *p, uint16_t value)
{
	p[0] = (uint8_t)value;
	p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)value;
	p[1] = (uint8_t)(value >> 8);
	p[2] = (uint8_t)(value >> 16);
	p[3] = (uint8_t)(value >> 24);
}

static void put64(uint8_t *p, uint64_t value)
{
	put32(p, (uint32_t)value);
	put32(p + 4, (uint32_t)(value >> 32));
}

static uint32_t crc32(const uint8_t *p, size_t bytes)
{
	uint32_t crc = ~UINT32_C(0);
	size_t i;

	for (i = 0; i < bytes; i++) {
		unsigned bit;

		crc ^= p[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^
				(UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1));
	}
	return ~crc;
}

static void header(uint8_t *p, uint32_t magic, uint16_t bytes, uint32_t flags)
{
	put32(p, magic);
	put16(p + 4, SPF_SCAN_PROTOCOL_VERSION);
	put16(p + 6, bytes);
	put32(p + 8, SPF_SCAN_PROTOCOL_FEATURES);
	put32(p + 12, flags);
}

static int check(const uint8_t *p, size_t actual, size_t expected,
			 uint32_t magic, uint32_t flags)
{
	if (!p)
		return -EINVAL;
	if (actual != expected)
		return -EMSGSIZE;
	{
		uint16_t version = (uint16_t)(p[4] | p[5] << 8);
		bool adaptive = magic == MAGIC_CAPS || magic == MAGIC_SETUP || magic == MAGIC_VISIT;
		bool control = magic == UINT32_C(0x51435053) || magic == UINT32_C(0x53435053);
		bool supported = version == SPF_SCAN_PROTOCOL_VERSION ||
			(adaptive && version >= SPF_SCAN_RUNTIME_RATE_VERSION && version <= SPF_SCAN_TARGET_DWELL_VERSION) ||
			(control && spf_scan_is_continuous(version)) ||
			(magic == MAGIC_TERMINAL && spf_scan_uses_bank(version));
		if (get32(p) != magic || !supported || (uint16_t)(p[6] | p[7] << 8) != expected)
			return -EPROTONOSUPPORT;
	}
	if (get32(p + 8) != SPF_SCAN_PROTOCOL_FEATURES || get32(p + 12) != flags ||
	    get32(p + expected - 4) != crc32(p, expected - 4))
		return -EBADMSG;
	return 0;
}

static bool all_zero(const uint8_t *p, size_t bytes)
{
	size_t i;

	for (i = 0; i < bytes; i++)
		if (p[i])
			return false;
	return true;
}

static bool digest_present(const uint8_t digest[32])
{
	return !all_zero(digest, 32);
}

int spf_scan_time_query_encode(void *wire, size_t bytes,
		const struct spf_scan_time_query *q)
{
	uint8_t *p = wire;
	if (!p || !q || !q->request || !q->session || !q->generation)
		return -EINVAL;
	if (bytes < SPF_SCAN_TIME_QUERY_BYTES) return -ENOSPC;
	memset(p, 0, SPF_SCAN_TIME_QUERY_BYTES);
	header(p, UINT32_C(0x51545053), SPF_SCAN_TIME_QUERY_BYTES, 1);
	put64(p + 16, q->request); put64(p + 24, q->session);
	put64(p + 32, q->generation);
	put32(p + 44, crc32(p, 44));
	return 0;
}

int spf_scan_time_query_decode(struct spf_scan_time_query *q,
		const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	int ret = check(p, bytes, SPF_SCAN_TIME_QUERY_BYTES, UINT32_C(0x51545053), 1);
	if (ret) return ret;
	if (!q || get32(p + 40) || !get64(p + 16) || !get64(p + 24) || !get64(p + 32))
		return -EINVAL;
	*q = (struct spf_scan_time_query){get64(p + 16), get64(p + 24), get64(p + 32)};
	return 0;
}

int spf_scan_time_encode(void *wire, size_t bytes, const struct spf_scan_time *t)
{
	uint8_t *p = wire;
	if (!p || !t || !t->identity.request || !t->identity.session ||
	    !t->identity.generation || all_zero(t->boot_id, 16) || !t->epoch ||
	    !t->sample_rate_hz || t->monotonic_after_ns < t->monotonic_before_ns)
		return -EINVAL;
	if (bytes < SPF_SCAN_TIME_BYTES) return -ENOSPC;
	memset(p, 0, SPF_SCAN_TIME_BYTES);
	header(p, UINT32_C(0x41545053), SPF_SCAN_TIME_BYTES, 1);
	put64(p + 16, t->identity.request); put64(p + 24, t->identity.session);
	put64(p + 32, t->identity.generation); memcpy(p + 40, t->boot_id, 16);
	put64(p + 56, t->epoch); put64(p + 64, t->counter);
	put64(p + 72, t->monotonic_before_ns); put64(p + 80, t->monotonic_after_ns);
	put32(p + 88, t->sample_rate_hz); put32(p + 92, 64);
	put64(p + 96, t->maximum_snapshot_age_ns);
	put32(p + 124, crc32(p, 124));
	return 0;
}

int spf_scan_time_decode(struct spf_scan_time *t, const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	uint8_t check_wire[SPF_SCAN_TIME_BYTES];
	int ret = check(p, bytes, SPF_SCAN_TIME_BYTES, UINT32_C(0x41545053), 1);
	if (ret) return ret;
	if (!t || get32(p + 92) != 64 || !all_zero(p + 104, 20)) return -EINVAL;
	memset(t, 0, sizeof(*t));
	t->identity = (struct spf_scan_time_query){get64(p + 16), get64(p + 24), get64(p + 32)};
	memcpy(t->boot_id, p + 40, 16); t->epoch = get64(p + 56);
	t->counter = get64(p + 64); t->monotonic_before_ns = get64(p + 72);
	t->monotonic_after_ns = get64(p + 80); t->sample_rate_hz = get32(p + 88);
	t->maximum_snapshot_age_ns = get64(p + 96);
	return spf_scan_time_encode(check_wire, sizeof(check_wire), t);
}

static uint32_t rate_flag(uint32_t rate)
{
	switch (rate) {
	case 1250000: return SPF_SCAN_RATE_1P25M;
	case 2500000: return SPF_SCAN_RATE_2P5M;
	case 5000000: return SPF_SCAN_RATE_5M;
	case 7500000: return SPF_SCAN_RATE_7P5M;
	case 8000000: return SPF_SCAN_RATE_8M;
	case 10000000: return SPF_SCAN_RATE_10M;
	case 15000000: return SPF_SCAN_RATE_15M;
	case 20000000: return SPF_SCAN_RATE_20M;
	case 30000000: return SPF_SCAN_RATE_30M;
	default: return 0;
	}
}

static bool rate_valid(uint32_t rate, uint16_t version)
{
	if (!version || version == SPF_SCAN_PROTOCOL_VERSION)
		return (rate_flag(rate) & SPF_SCAN_RATE_MASK_FIXED) != 0;
	if (version == SPF_SCAN_RANDOM_DWELL_VERSION)
		return (rate_flag(rate) & SPF_SCAN_RATE_MASK_RANDOM_DWELL) != 0;
	if (spf_scan_uses_bank(version))
		return rate == 10000000;
	if (version == SPF_SCAN_CONTINUOUS_ORDERED_VERSION)
		return (rate_flag(rate) & SPF_SCAN_RATE_MASK_CONTINUOUS) != 0;
	if (version == SPF_SCAN_FIXED_DWELL_VERSION)
		return rate == 2500000;
	return version == SPF_SCAN_RUNTIME_RATE_VERSION && spf_scan_rate_valid(rate);
}

static void rate_header(uint8_t *p, uint16_t version)
{
	if (version)
		put16(p + 4, version);
}

static uint16_t rate_version(const uint8_t *p)
{
	/* Keep legacy zero-initialized C callers and structures compatible. */
	return p[4] == SPF_SCAN_PROTOCOL_VERSION ? 0 : p[4];
}

int spf_scan_control_encode(void *wire, size_t bytes, const struct spf_scan_control *q)
{
	uint8_t *p = wire;
	if (!p || !q || !q->request || !q->session || !q->generation || (q->flags != 1 && q->flags != 2)) return -EINVAL;
	if (q->protocol_version && !spf_scan_is_continuous(q->protocol_version)) return -EINVAL;
	if (bytes < SPF_SCAN_CONTROL_BYTES) return -ENOSPC;
	memset(p, 0, SPF_SCAN_CONTROL_BYTES);
	header(p, UINT32_C(0x51435053), SPF_SCAN_CONTROL_BYTES, q->flags);
	rate_header(p, spf_scan_uses_bank(q->protocol_version) ? q->protocol_version : SPF_SCAN_CONTINUOUS_ORDERED_VERSION);
	put64(p + 16, q->request); put64(p + 24, q->session); put64(p + 32, q->generation);
	put32(p + 44, crc32(p, 44));
	return 0;
}
int spf_scan_control_decode(struct spf_scan_control *q, const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	uint32_t flags;
	int ret;
	if (!p || bytes != SPF_SCAN_CONTROL_BYTES) return -EMSGSIZE;
	flags = get32(p + 12);
	if (flags != 1 && flags != 2) return -EINVAL;
	ret = check(p, bytes, SPF_SCAN_CONTROL_BYTES, UINT32_C(0x51435053), flags);
	if (ret) return ret;
	if (!q || !spf_scan_is_continuous(p[4]) || get32(p + 40) || !get64(p + 16) || !get64(p + 24) || !get64(p + 32)) return -EINVAL;
	*q = (struct spf_scan_control){ get64(p + 16), get64(p + 24), get64(p + 32), flags, spf_scan_uses_bank(p[4]) ? p[4] : 0 };
	return 0;
}
int spf_scan_status_encode(void *wire, size_t bytes, const struct spf_scan_status *s)
{
	uint8_t *p = wire;
	if (!p || !s || !s->identity.request || !s->identity.session || !s->identity.generation || s->state < 1 || s->state > 4) return -EINVAL;
	if (spf_scan_uses_bank(s->identity.protocol_version) && s->target != UINT32_MAX &&
	    s->target >= spf_scan_target_capacity(s->identity.protocol_version)) return -EINVAL;
	if (bytes < SPF_SCAN_STATUS_BYTES) return -ENOSPC;
	memset(p, 0, SPF_SCAN_STATUS_BYTES);
	header(p, UINT32_C(0x53435053), SPF_SCAN_STATUS_BYTES, 1);
	rate_header(p, spf_scan_uses_bank(s->identity.protocol_version) ? s->identity.protocol_version : SPF_SCAN_CONTINUOUS_ORDERED_VERSION);
	put64(p+16,s->identity.request); put64(p+24,s->identity.session); put64(p+32,s->identity.generation);
	put64(p+40,s->planned); put64(p+48,s->delivered); put64(p+56,s->counter);
	put64(p+64,s->valid_start); put64(p+72,s->valid_end); put64(p+80,s->sweep);
	put32(p+88,s->state); put32(p+92,s->target); put32(p+96,s->queued_visits); put32(p+100,(uint32_t)s->error);
	put32(p+104,s->terminal_state); put32(p+108,s->terminal_reason); put64(p+112,s->restore_after); put32(p+120,s->restored_flags);
	put32(p+124,crc32(p,124));
	return 0;
}
int spf_scan_status_decode(struct spf_scan_status *s, const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	int ret = check(p, bytes, SPF_SCAN_STATUS_BYTES, UINT32_C(0x53435053), 1);
	if (ret) return ret;
	if (!s || !spf_scan_is_continuous(p[4])) return -EINVAL;
	memset(s,0,sizeof(*s));
	s->identity=(struct spf_scan_control){get64(p+16),get64(p+24),get64(p+32),1,spf_scan_uses_bank(p[4]) ? p[4] : 0};
	s->planned=get64(p+40); s->delivered=get64(p+48); s->counter=get64(p+56);
	s->valid_start=get64(p+64); s->valid_end=get64(p+72); s->sweep=get64(p+80);
	s->state=get32(p+88); s->target=get32(p+92); s->queued_visits=get32(p+96); s->error=(int32_t)get32(p+100);
	s->terminal_state=get32(p+104); s->terminal_reason=get32(p+108); s->restore_after=get64(p+112); s->restored_flags=get32(p+120);
	if (!s->identity.request || !s->identity.session || !s->identity.generation || s->state < 1 || s->state > 4) return -EINVAL;
	if (spf_scan_uses_bank(s->identity.protocol_version) && s->target != UINT32_MAX &&
	    s->target >= spf_scan_target_capacity(s->identity.protocol_version)) return -EINVAL;
	return 0;
}

void spf_scan_caps_default(struct spf_scan_caps *caps)
{
	if (!caps)
		return;
	*caps = (struct spf_scan_caps) {
		.rate_mask = SPF_SCAN_RATE_MASK_FIXED,
		.rx_mask = SPF_SCAN_RX1_RX2,
		.formats = SPF_SCAN_FORMAT_CI16,
		.maximum_targets = SPF_SCAN_TARGETS,
		.maximum_fastlock_profiles = SPF_SCAN_TARGETS,
		.minimum_dwell_ms = 20,
		.maximum_dwell_ms = 240,
		.maximum_duration_ms = 300000,
		.maximum_queue_bytes = UINT64_C(200000000),
		.maximum_queue_age_ms = 10000,
		.feedback_capacity = SPF_SCAN_ACK_CAPACITY,
		.maximum_feedback_age_ms = 10000,
		.maximum_application_delay_ms = 10000,
		.maximum_analog_bandwidth_hz = 56000000,
		.source_counter_bits = 64,
	};
}

static bool bank_rx_mask_valid(uint16_t version, uint32_t mask)
{
	return mask == SPF_SCAN_RX1_RX2 ||
		(version == SPF_SCAN_TARGET_DWELL_VERSION && mask == SPF_SCAN_RX1);
}

static bool dual_rx_query(uint16_t query)
{
	return query == SPF_SCAN_RANDOM_DWELL_VERSION ||
		query == SPF_SCAN_FIXED_DWELL_VERSION || spf_scan_uses_bank(query);
}

/* Available scan elements come from the ADC device, independently of which
 * channels the caller last enabled. The legacy position queries require both
 * receivers; v8 RX1 has an explicit opt-in command. */
int spf_scan_capability_rx_mask(uint16_t query, uint32_t adc_scan_mask,
				uint32_t *rx_mask)
{
	if (!rx_mask)
		return -EINVAL;
	if (adc_scan_mask != 0x03 && adc_scan_mask != 0x0f)
		return -EOPNOTSUPP;
	if (query == SPF_SCAN_TARGET_DWELL_RX1_CAPS) {
		*rx_mask = SPF_SCAN_RX1;
		return 0;
	}
	if (adc_scan_mask == 0x03 && dual_rx_query(query))
		return -EOPNOTSUPP;
	*rx_mask = adc_scan_mask == 0x03 ? SPF_SCAN_RX1 : SPF_SCAN_RX1_RX2;
	return 0;
}

static int caps_validate(const struct spf_scan_caps *caps)
{
	if (!caps)
		return -EINVAL;
	if (spf_scan_is_continuous(caps->protocol_version)) {
		if (caps->rate_mode || caps->minimum_rate_hz || caps->maximum_rate_hz ||
		    (spf_scan_uses_bank(caps->protocol_version) ? caps->rate_mask != SPF_SCAN_RATE_10M :
		    (caps->rate_mask != SPF_SCAN_RATE_2P5M &&
		     caps->rate_mask != SPF_SCAN_RATE_MASK_CONTINUOUS)) || caps->minimum_dwell_ms != 20 ||
		    caps->maximum_dwell_ms != (caps->protocol_version == SPF_SCAN_TARGET_DWELL_VERSION ?
		     SPF_SCAN_MAX_TARGET_DWELL_MS : 20) || caps->maximum_duration_ms)
			return -EINVAL;
	} else if (caps->protocol_version == SPF_SCAN_RANDOM_DWELL_VERSION) {
		if (caps->rate_mode != SPF_SCAN_RATE_MODE_GAIN_OBSERVATION ||
		    caps->minimum_rate_hz || caps->maximum_rate_hz ||
		    (caps->rate_mask != SPF_SCAN_RATE_MASK_RANDOM_DWELL &&
		     caps->rate_mask != (SPF_SCAN_RATE_MASK_RANDOM_DWELL & ~SPF_SCAN_RATE_1P25M)) ||
		    caps->minimum_dwell_ms != 120 || caps->maximum_dwell_ms != 360)
			return -EINVAL;
	} else if (caps->protocol_version == SPF_SCAN_FIXED_DWELL_VERSION) {
		if (caps->rate_mode || caps->minimum_rate_hz || caps->maximum_rate_hz ||
		    caps->rate_mask != SPF_SCAN_RATE_2P5M ||
		    caps->minimum_dwell_ms != 120 || caps->maximum_dwell_ms != 360)
			return -EINVAL;
	} else if (caps->protocol_version == SPF_SCAN_RUNTIME_RATE_VERSION) {
		if (caps->rate_mode != SPF_SCAN_RATE_MODE_SETUP_VALIDATED ||
		    caps->minimum_rate_hz < SPF_SCAN_RATE_MIN ||
		    caps->maximum_rate_hz > SPF_SCAN_RATE_MAX ||
		    caps->minimum_rate_hz > caps->maximum_rate_hz)
			return -EINVAL;
	} else if ((caps->protocol_version &&
		    caps->protocol_version != SPF_SCAN_PROTOCOL_VERSION) ||
		   caps->rate_mode || caps->minimum_rate_hz || caps->maximum_rate_hz) {
		return -EINVAL;
	}
	if (!caps || (!spf_scan_is_continuous(caps->protocol_version) &&
	    caps->protocol_version != SPF_SCAN_RANDOM_DWELL_VERSION &&
	    caps->protocol_version != SPF_SCAN_FIXED_DWELL_VERSION &&
	    caps->rate_mask != SPF_SCAN_RATE_MASK_FIXED) ||
	    (caps->rx_mask != SPF_SCAN_RX1_RX2 &&
	     (caps->rx_mask != SPF_SCAN_RX1 ||
	      (dual_rx_query(caps->protocol_version) &&
	       caps->protocol_version != SPF_SCAN_TARGET_DWELL_VERSION))) || caps->formats != SPF_SCAN_FORMAT_CI16 ||
	    caps->maximum_targets != spf_scan_target_capacity(caps->protocol_version) ||
	    caps->maximum_fastlock_profiles != SPF_SCAN_TARGETS ||
	    (!spf_scan_is_continuous(caps->protocol_version) &&
	     caps->protocol_version != SPF_SCAN_RANDOM_DWELL_VERSION &&
	     caps->protocol_version != SPF_SCAN_FIXED_DWELL_VERSION &&
	     (caps->minimum_dwell_ms != 20 || caps->maximum_dwell_ms != 240)) ||
	    (!spf_scan_is_continuous(caps->protocol_version) && caps->maximum_duration_ms != 300000) ||
	    caps->maximum_queue_bytes != UINT64_C(200000000) ||
	    caps->maximum_queue_age_ms != 10000 ||
	    caps->feedback_capacity != SPF_SCAN_ACK_CAPACITY ||
	    caps->maximum_feedback_age_ms != 10000 ||
	    caps->maximum_application_delay_ms != 10000 ||
	    caps->maximum_analog_bandwidth_hz != 56000000 ||
	    caps->source_counter_bits != 64)
		return -EINVAL;
	return 0;
}

int spf_scan_setup_policy(const struct spf_scan_setup *setup,
			  struct spf_scan_policy_config *policy)
{
	unsigned i;

	if (!setup || !policy || setup->target_count > spf_scan_target_capacity(setup->protocol_version))
		return -EINVAL;
	memset(policy, 0, sizeof(*policy));
	policy->session = setup->session;
	policy->protocol_version = setup->protocol_version;
	policy->generation = setup->generation;
	policy->seed = setup->seed;
	policy->source_rate_hz = setup->source_rate_hz;
	policy->targets = setup->target_count;
	policy->duration_ms = setup->duration_ms;
	policy->dwell_ms = setup->dwell_ms;
	policy->transition_budget_ms = setup->transition_budget_ms;
	policy->maximum_revisit_ms = setup->maximum_revisit_ms;
	policy->feedback_age_ms = setup->feedback_age_ms;
	policy->application_delay_ms = setup->application_delay_ms;
	policy->decay_ms = setup->decay_ms;
	policy->maximum_boost = setup->maximum_boost;
	memcpy(policy->analysis_digest, setup->analysis_digest,
	       sizeof(policy->analysis_digest));
	for (i = 0; i < setup->target_count; i++) {
		policy->baseline[i] = setup->targets[i].baseline_weight;
		policy->target_dwell_ms[i] = setup->targets[i].dwell_ms;
	}
	return 0;
}

int spf_scan_setup_validate(const struct spf_scan_setup *setup)
{
	struct spf_scan_policy_config policy;
	uint32_t profiles = 0;
	unsigned i, j;

	if (!setup || (spf_scan_uses_bank(setup->protocol_version) &&
	    (setup->source_rate_hz != 10000000 ||
	     setup->analog_bandwidth_hz != 8000000 ||
	     !bank_rx_mask_valid(setup->protocol_version, setup->rx_mask) ||
	     setup->transition_budget_ms < 20 ||
	     (spf_scan_uses_variable_bank(setup->protocol_version) && setup->transition_budget_ms != 20))) || !rate_valid(setup->source_rate_hz, setup->protocol_version) ||
	    setup->analog_bandwidth_hz < 200000 ||
	    setup->analog_bandwidth_hz > setup->source_rate_hz ||
	    !setup->maximum_queue_bytes ||
	    setup->maximum_queue_bytes > UINT64_C(200000000) ||
	    !setup->maximum_queue_age_ms || setup->maximum_queue_age_ms > 10000 ||
	    !setup->maximum_queue_visits || setup->maximum_queue_visits > 64 ||
	    !setup->target_count || setup->target_count > spf_scan_target_capacity(setup->protocol_version) ||
	    (setup->rx_mask != SPF_SCAN_RX1 &&
	     setup->rx_mask != SPF_SCAN_RX1_RX2) ||
	    ((setup->protocol_version == SPF_SCAN_RANDOM_DWELL_VERSION ||
	      setup->protocol_version == SPF_SCAN_FIXED_DWELL_VERSION) &&
	     setup->rx_mask != SPF_SCAN_RX1_RX2) ||
	    setup->format != SPF_SCAN_FORMAT_CI16 ||
	    setup->flags != SPF_SCAN_SETUP_FLAGS ||
	    !digest_present(setup->analysis_digest))
		return -EINVAL;
	for (i = 0; i < setup->target_count; i++) {
		const struct spf_scan_target *target = &setup->targets[i];

		if (target->profile >= SPF_SCAN_TARGETS ||
		    (!spf_scan_uses_bank(setup->protocol_version) && profiles & (1U << target->profile)) ||
		    target->frequency_hz < UINT64_C(70000000) ||
		    target->frequency_hz > UINT64_C(6000000000) ||
		    !target->baseline_weight || target->baseline_weight > 1024 ||
		    (spf_scan_is_continuous(setup->protocol_version) && target->baseline_weight != 1))
			return -EINVAL;
		if (spf_scan_uses_bank(setup->protocol_version) &&
		    (target->channel != i || target->profile != i % SPF_SCAN_TARGETS ||
		     crc32(target->profile_values, 16) != target->profile_crc32))
			return -EINVAL;
		if (!spf_scan_uses_bank(setup->protocol_version) &&
		    !all_zero(target->profile_values, 16))
			return -EINVAL;
		profiles |= 1U << target->profile;
		for (j = 0; j < i; j++)
			if (setup->targets[j].channel == target->channel)
				return -EINVAL;
	}
	for (; i < SPF_SCAN_LOGICAL_TARGETS; i++) {
		const struct spf_scan_target zero = { 0 };

		if (memcmp(&setup->targets[i], &zero, sizeof(zero)))
			return -EINVAL;
	}
	spf_scan_setup_policy(setup, &policy);
	return spf_scan_policy_validate(&policy);
}

int spf_scan_caps_encode(void *wire, size_t bytes,
			 const struct spf_scan_caps *caps)
{
	uint8_t p[SPF_SCAN_CAPS_BYTES] = { 0 };

	if (!wire || caps_validate(caps))
		return -EINVAL;
	if (bytes < sizeof(p))
		return -ENOSPC;
	header(p, MAGIC_CAPS, sizeof(p), 0);
	rate_header(p, caps->protocol_version);
	put32(p + 16, caps->rate_mask);
	put32(p + 20, caps->rx_mask);
	put32(p + 24, caps->formats);
	put32(p + 28, caps->maximum_targets);
	put32(p + 32, caps->maximum_fastlock_profiles);
	put32(p + 36, caps->minimum_dwell_ms);
	put32(p + 40, caps->maximum_dwell_ms);
	put32(p + 44, caps->maximum_duration_ms);
	put64(p + 48, caps->maximum_queue_bytes);
	put32(p + 56, caps->maximum_queue_age_ms);
	put32(p + 60, caps->feedback_capacity);
	put32(p + 64, caps->maximum_feedback_age_ms);
	put32(p + 68, caps->maximum_application_delay_ms);
	put32(p + 72, caps->maximum_analog_bandwidth_hz);
	put32(p + 76, caps->source_counter_bits);
	put32(p + 80, caps->rate_mode);
	put32(p + 84, caps->minimum_rate_hz);
	put32(p + 88, caps->maximum_rate_hz);
	put32(p + 92, crc32(p, 92));
	memcpy(wire, p, sizeof(p));
	return 0;
}

int spf_scan_caps_decode(struct spf_scan_caps *caps,
			 const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_caps out;
	int ret = check(p, bytes, SPF_SCAN_CAPS_BYTES, MAGIC_CAPS, 0);

	if (!caps)
		return -EINVAL;
	if (ret)
		return ret;
	if (!rate_version(p) && !all_zero(p + 80, 12))
		return -EBADMSG;
	out = (struct spf_scan_caps) {
		.protocol_version = rate_version(p),
		.rate_mode = get32(p + 80), .minimum_rate_hz = get32(p + 84),
		.maximum_rate_hz = get32(p + 88),
		.rate_mask = get32(p + 16), .rx_mask = get32(p + 20),
		.formats = get32(p + 24), .maximum_targets = get32(p + 28),
		.maximum_fastlock_profiles = get32(p + 32),
		.minimum_dwell_ms = get32(p + 36), .maximum_dwell_ms = get32(p + 40),
		.maximum_duration_ms = get32(p + 44), .maximum_queue_bytes = get64(p + 48),
		.maximum_queue_age_ms = get32(p + 56), .feedback_capacity = get32(p + 60),
		.maximum_feedback_age_ms = get32(p + 64),
		.maximum_application_delay_ms = get32(p + 68),
		.maximum_analog_bandwidth_hz = get32(p + 72),
		.source_counter_bits = get32(p + 76),
	};
	if (caps_validate(&out))
		return -EBADMSG;
	*caps = out;
	return 0;
}

static size_t setup_bytes(uint16_t version)
{
	if (version == SPF_SCAN_TARGET_DWELL_VERSION)
		return SPF_SCAN_TARGET_DWELL_SETUP_BYTES;
	if (version == SPF_SCAN_VARIABLE_VERSION)
		return SPF_SCAN_VARIABLE_SETUP_BYTES;
	return version == SPF_SCAN_POSITION_VERSION ? SPF_SCAN_POSITION_SETUP_BYTES : SPF_SCAN_SETUP_BYTES;
}

size_t spf_scan_visit_bytes(uint16_t version)
{
	if (version == SPF_SCAN_TARGET_DWELL_VERSION)
		return SPF_SCAN_TARGET_DWELL_VISIT_BYTES;
	if (version == SPF_SCAN_VARIABLE_VERSION)
		return SPF_SCAN_VARIABLE_VISIT_BYTES;
	return version == SPF_SCAN_POSITION_VERSION ? SPF_SCAN_POSITION_VISIT_BYTES : SPF_SCAN_VISIT_BYTES;
}

static size_t target_stride(uint16_t version)
{
	if (version == SPF_SCAN_TARGET_DWELL_VERSION)
		return 44;
	return spf_scan_uses_bank(version) ? 40 : 24;
}

int spf_scan_setup_encode(void *wire, size_t bytes,
			  const struct spf_scan_setup *setup)
{
	uint8_t p[SPF_SCAN_TARGET_DWELL_SETUP_BYTES] = { 0 };
	size_t size, count, stride;
	unsigned i;

	if (!wire || spf_scan_setup_validate(setup))
		return -EINVAL;
	size = setup_bytes(setup->protocol_version);
	count = spf_scan_target_capacity(setup->protocol_version);
	stride = target_stride(setup->protocol_version);
	if (bytes < size)
		return -ENOSPC;
	header(p, MAGIC_SETUP, (uint16_t)size, SPF_SCAN_SETUP_FLAGS);
	rate_header(p, setup->protocol_version);
	put64(p + 16, setup->session); put64(p + 24, setup->generation);
	put64(p + 32, setup->seed); put32(p + 40, setup->source_rate_hz);
	put32(p + 44, setup->analog_bandwidth_hz); put32(p + 48, setup->duration_ms);
	put32(p + 52, setup->dwell_ms); put32(p + 56, setup->transition_budget_ms);
	put32(p + 60, setup->maximum_revisit_ms); put32(p + 64, setup->feedback_age_ms);
	put32(p + 68, setup->application_delay_ms); put32(p + 72, setup->decay_ms);
	put32(p + 76, setup->maximum_boost); put64(p + 80, setup->maximum_queue_bytes);
	put32(p + 88, setup->maximum_queue_age_ms);
	put32(p + 92, setup->maximum_queue_visits); put32(p + 96, setup->target_count);
	put32(p + 100, setup->rx_mask); put32(p + 104, setup->format);
	memcpy(p + 112, setup->analysis_digest, 32);
	for (i = 0; i < count; i++) {
		uint8_t *target = p + 144 + i * stride;

		put32(target, setup->targets[i].channel);
		put32(target + 4, setup->targets[i].profile);
		put64(target + 8, setup->targets[i].frequency_hz);
		put32(target + 16, setup->targets[i].baseline_weight);
		put32(target + 20, setup->targets[i].profile_crc32);
		if (spf_scan_uses_bank(setup->protocol_version))
			memcpy(target + 24, setup->targets[i].profile_values, 16);
		if (setup->protocol_version == SPF_SCAN_TARGET_DWELL_VERSION)
			put32(target + 40, setup->targets[i].dwell_ms);
	}
	put32(p + size - 4, crc32(p, size - 4));
	memcpy(wire, p, size);
	return 0;
}

int spf_scan_setup_decode(struct spf_scan_setup *setup,
			  const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_setup out = { 0 };
	unsigned i;
	uint16_t version = p && bytes >= 16 ? rate_version(p) : 0;
	size_t size = setup_bytes(version), count = spf_scan_target_capacity(version);
	size_t stride = target_stride(version);
	int ret = check(p, bytes, size, MAGIC_SETUP,
			SPF_SCAN_SETUP_FLAGS);

	if (!setup)
		return -EINVAL;
	if (ret)
		return ret;
	if (get32(p + 108) || !all_zero(p + 144 + count * stride, 12))
		return -EBADMSG;
	out.protocol_version = rate_version(p);
	out.session = get64(p + 16); out.generation = get64(p + 24);
	out.seed = get64(p + 32); out.source_rate_hz = get32(p + 40);
	out.analog_bandwidth_hz = get32(p + 44); out.duration_ms = get32(p + 48);
	out.dwell_ms = get32(p + 52); out.transition_budget_ms = get32(p + 56);
	out.maximum_revisit_ms = get32(p + 60); out.feedback_age_ms = get32(p + 64);
	out.application_delay_ms = get32(p + 68); out.decay_ms = get32(p + 72);
	out.maximum_boost = get32(p + 76); out.maximum_queue_bytes = get64(p + 80);
	out.maximum_queue_age_ms = get32(p + 88); out.maximum_queue_visits = get32(p + 92);
	out.target_count = get32(p + 96); out.rx_mask = get32(p + 100);
	out.format = get32(p + 104); out.flags = get32(p + 12);
	memcpy(out.analysis_digest, p + 112, 32);
	for (i = 0; i < count; i++) {
		const uint8_t *target = p + 144 + i * stride;

		out.targets[i].channel = get32(target);
		out.targets[i].profile = get32(target + 4);
		out.targets[i].frequency_hz = get64(target + 8);
		out.targets[i].baseline_weight = get32(target + 16);
		out.targets[i].profile_crc32 = get32(target + 20);
		if (spf_scan_uses_bank(version))
			memcpy(out.targets[i].profile_values, target + 24, 16);
		if (version == SPF_SCAN_TARGET_DWELL_VERSION)
			out.targets[i].dwell_ms = get32(target + 40);
	}
	if (spf_scan_setup_validate(&out))
		return -EBADMSG;
	*setup = out;
	return 0;
}

static int visit_validate(const struct spf_scan_visit_record *visit)
{
	uint64_t samples, requested;
	unsigned count;

	if (!visit || !visit->session || !visit->generation ||
	    visit->transition_before > visit->transition_after ||
	    visit->transition_after > visit->valid_start ||
	    visit->valid_start > visit->valid_end ||
	    visit->frequency_hz < UINT64_C(70000000) ||
	    visit->frequency_hz > UINT64_C(6000000000) ||
	    !rate_valid(visit->source_rate_hz, visit->protocol_version) ||
	    visit->analog_bandwidth_hz < 200000 ||
	    visit->analog_bandwidth_hz > 56000000 ||
	    visit->target >= spf_scan_target_capacity(visit->protocol_version) || visit->profile >= SPF_SCAN_TARGETS ||
	    visit->result > SPF_VISIT_CANCELLED ||
	    visit->eligible_mask >> spf_scan_target_capacity(visit->protocol_version) ||
	    !(visit->flags & SPF_SCAN_VISIT_FLAGS) ||
	    visit->flags & ~SPF_SCAN_VISIT_FLAG_MASK)
		return -EINVAL;
	if (spf_scan_uses_variable_bank(visit->protocol_version)) {
		if (!visit->target_count || visit->target_count > SPF_SCAN_LOGICAL_TARGETS ||
		    visit->eligible_mask != (UINT64_C(1) << visit->target) ||
		    visit->analog_bandwidth_hz != 8000000)
			return -EINVAL;
	}
	count = spf_scan_uses_variable_bank(visit->protocol_version) ?
		visit->target_count : SPF_SCAN_POSITION_TARGETS;
	if (spf_scan_uses_bank(visit->protocol_version) &&
	    (visit->target != visit->visit % count || visit->profile != visit->target % 8 ||
	     visit->sweep != visit->visit / count || !bank_rx_mask_valid(visit->protocol_version, visit->rx_mask) ||
	     !digest_present(visit->analysis_digest) ||
	     (visit->result == SPF_VISIT_COMPLETE &&
	      (!visit->slot_generation || !visit->verified_frequency_hz ||
	       (visit->verified_frequency_hz > visit->frequency_hz ?
	        visit->verified_frequency_hz - visit->frequency_hz :
	        visit->frequency_hz - visit->verified_frequency_hz) > 2 ||
	       visit->transition_before > visit->load_after ||
	       visit->load_after > visit->recall_before ||
	       visit->recall_before > visit->transition_after ||
	       visit->valid_start - visit->transition_after < 200000 ||
	       visit->valid_start < visit->selection_counter ||
	       visit->valid_start - visit->selection_counter < 200000))))
		return -EINVAL;
	if (visit->protocol_version == SPF_SCAN_TARGET_DWELL_VERSION) {
		if (visit->dwell_ms < SPF_SCAN_MIN_TARGET_DWELL_MS || visit->dwell_ms > SPF_SCAN_MAX_TARGET_DWELL_MS)
			return -EINVAL;
	} else if (visit->dwell_ms) {
		return -EINVAL;
	}
	requested = spf_scan_ticks(visit->source_rate_hz, visit->dwell_ms ? visit->dwell_ms : 20);
	samples = visit->valid_end - visit->valid_start;
	if (samples > UINT64_MAX / 8 ||
	    (spf_scan_uses_variable_bank(visit->protocol_version) &&
	     visit->iq_bytes != samples * (visit->rx_mask == SPF_SCAN_RX1 ? 4U : 8U)))
		return -EINVAL;
	if ((!spf_scan_is_continuous(visit->protocol_version) &&
	     (visit->result == SPF_VISIT_COMPLETE) != !!visit->iq_bytes) ||
	    (spf_scan_is_continuous(visit->protocol_version) &&
	     (samples > requested ||
	      (visit->result == SPF_VISIT_COMPLETE &&
	       samples != requested))) ||
	    ((visit->result == SPF_VISIT_COMPLETE || spf_scan_is_continuous(visit->protocol_version)) &&
	     visit->iq_bytes != samples * 4 && visit->iq_bytes != samples * 8) ||
	    (visit->gain_valid &&
	     (visit->protocol_version != SPF_SCAN_RANDOM_DWELL_VERSION ||
	      visit->gain_counter < visit->valid_end ||
	      visit->rx1_gain_index > UINT8_C(0x7f) ||
	      visit->rx2_gain_index > UINT8_C(0x7f))) ||
	    (!visit->gain_valid &&
	     (visit->gain_counter || visit->gain_read_duration_ns ||
	      visit->rx1_gain_index || visit->rx2_gain_index)))
		return -EINVAL;
	return 0;
}

int spf_scan_visit_encode(void *wire, size_t bytes,
			  const struct spf_scan_visit_record *visit)
{
	uint8_t p[SPF_SCAN_TARGET_DWELL_VISIT_BYTES] = { 0 };
	size_t size = spf_scan_visit_bytes(visit ? visit->protocol_version : 0);

	if (!wire || visit_validate(visit))
		return -EINVAL;
	if (bytes < size)
		return -ENOSPC;
	header(p, MAGIC_VISIT, (uint16_t)size, visit->flags);
	rate_header(p, visit->protocol_version);
	put64(p + 16, visit->session); put64(p + 24, visit->generation);
	put64(p + 32, visit->visit); put64(p + 40, visit->selection_counter);
	put64(p + 48, visit->transition_before); put64(p + 56, visit->transition_after);
	put64(p + 64, visit->valid_start); put64(p + 72, visit->valid_end);
	put64(p + 80, visit->frequency_hz); put64(p + 88, visit->iq_bytes);
	put64(p + 96, visit->missing_samples_before);
	put32(p + 104, visit->analog_bandwidth_hz); put32(p + 108, visit->source_rate_hz);
	put32(p + 112, visit->target); put32(p + 116, visit->profile);
	put32(p + 120, visit->result); put32(p + 124, (uint32_t)visit->eligible_mask);
	put32(p + 128, visit->effective_weight); put32(p + 132, visit->profile_crc32);
	put32(p + 136, visit->flags);
	if (spf_scan_uses_bank(visit->protocol_version)) {
		put64(p + 140, visit->load_after); put64(p + 148, visit->recall_before);
		put64(p + 156, visit->sweep); put64(p + 164, visit->slot_generation);
		put64(p + 172, visit->verified_frequency_hz);
		put32(p + 180, visit->profile_identity_crc32); put32(p + 184, visit->rx_mask);
		memcpy(p + 188, visit->analysis_digest, 32);
		if (spf_scan_uses_variable_bank(visit->protocol_version)) {
			put32(p + 220, (uint32_t)(visit->eligible_mask >> 32));
			put32(p + 224, visit->target_count);
			if (visit->protocol_version == SPF_SCAN_TARGET_DWELL_VERSION)
				put32(p + 228, visit->dwell_ms);
		}
		put32(p + size - 4, crc32(p, size - 4));
		memcpy(wire, p, size);
		return 0;
	}
	put64(p + 140, visit->gain_counter);
	p[148] = visit->rx1_gain_index; p[149] = visit->rx2_gain_index;
	p[150] = visit->gain_valid; put32(p + 152, visit->gain_read_duration_ns);
	put32(p + 156, crc32(p, 156));
	memcpy(wire, p, size);
	return 0;
}

int spf_scan_visit_decode(struct spf_scan_visit_record *visit,
			  const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_visit_record out = { 0 };
	size_t size = spf_scan_visit_bytes(p && bytes >= 16 ? rate_version(p) : 0);
	int ret;

	if (!visit)
		return -EINVAL;
	if (!p || bytes != size)
		return !p ? -EINVAL : -EMSGSIZE;
	ret = check(p, bytes, size, MAGIC_VISIT, get32(p + 12));
	if (ret)
		return ret;
	out.protocol_version = rate_version(p);
	out.session = get64(p + 16); out.generation = get64(p + 24);
	out.visit = get64(p + 32); out.selection_counter = get64(p + 40);
	out.transition_before = get64(p + 48); out.transition_after = get64(p + 56);
	out.valid_start = get64(p + 64); out.valid_end = get64(p + 72);
	out.frequency_hz = get64(p + 80); out.iq_bytes = get64(p + 88);
	out.missing_samples_before = get64(p + 96);
	out.analog_bandwidth_hz = get32(p + 104); out.source_rate_hz = get32(p + 108);
	out.target = get32(p + 112); out.profile = get32(p + 116);
	out.result = get32(p + 120); out.eligible_mask = get32(p + 124);
	out.effective_weight = get32(p + 128); out.profile_crc32 = get32(p + 132);
	out.flags = get32(p + 136);
	if (spf_scan_uses_bank(out.protocol_version)) {
		if (spf_scan_uses_variable_bank(out.protocol_version)) {
			out.eligible_mask |= (uint64_t)get32(p + 220) << 32;
			out.target_count = get32(p + 224);
			if (out.protocol_version == SPF_SCAN_TARGET_DWELL_VERSION)
				out.dwell_ms = get32(p + 228);
		}
		out.load_after = get64(p + 140); out.recall_before = get64(p + 148);
		out.sweep = get64(p + 156); out.slot_generation = get64(p + 164);
		out.verified_frequency_hz = get64(p + 172);
		out.profile_identity_crc32 = get32(p + 180); out.rx_mask = get32(p + 184);
		memcpy(out.analysis_digest, p + 188, 32);
	} else {
	out.gain_counter = get64(p + 140);
	out.rx1_gain_index = p[148]; out.rx2_gain_index = p[149];
	out.gain_valid = p[150]; out.gain_read_duration_ns = get32(p + 152);
	if (p[151] || out.gain_valid > 1)
		return -EBADMSG;
	}
	if (out.flags != get32(p + 12) || visit_validate(&out))
		return -EBADMSG;
	*visit = out;
	return 0;
}

static int feedback_validate(const struct spf_scan_feedback *feedback)
{
	if (!feedback || !feedback->session || !feedback->generation ||
	    !feedback->sequence || feedback->valid_start >= feedback->valid_end ||
	    feedback->target >= SPF_SCAN_TARGETS ||
	    feedback->outcome > SPF_SCAN_QUIET ||
	    !digest_present(feedback->analysis_digest))
		return -EINVAL;
	return 0;
}

int spf_scan_feedback_encode(void *wire, size_t bytes,
			     const struct spf_scan_feedback *feedback)
{
	uint8_t p[SPF_SCAN_FEEDBACK_BYTES] = { 0 };

	if (!wire || feedback_validate(feedback))
		return -EINVAL;
	if (bytes < sizeof(p))
		return -ENOSPC;
	header(p, MAGIC_FEEDBACK, sizeof(p), 0);
	put64(p + 16, feedback->session); put64(p + 24, feedback->generation);
	put64(p + 32, feedback->sequence); put64(p + 40, feedback->visit);
	put64(p + 48, feedback->valid_start); put64(p + 56, feedback->valid_end);
	put32(p + 64, feedback->target); put32(p + 68, feedback->outcome);
	memcpy(p + 72, feedback->analysis_digest, 32);
	put32(p + 108, crc32(p, 108));
	memcpy(wire, p, sizeof(p));
	return 0;
}

int spf_scan_feedback_decode(struct spf_scan_feedback *feedback,
			     const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_feedback out = { 0 };
	int ret = check(p, bytes, SPF_SCAN_FEEDBACK_BYTES, MAGIC_FEEDBACK, 0);

	if (!feedback)
		return -EINVAL;
	if (ret)
		return ret;
	if (get32(p + 104))
		return -EBADMSG;
	out.session = get64(p + 16); out.generation = get64(p + 24);
	out.sequence = get64(p + 32); out.visit = get64(p + 40);
	out.valid_start = get64(p + 48); out.valid_end = get64(p + 56);
	out.target = get32(p + 64); out.outcome = get32(p + 68);
	memcpy(out.analysis_digest, p + 72, 32);
	if (feedback_validate(&out))
		return -EBADMSG;
	*feedback = out;
	return 0;
}

static int ack_validate(const struct spf_scan_ack *ack)
{
	if (!ack || !ack->sequence || ack->target >= SPF_SCAN_TARGETS ||
	    ack->result > SPF_SCAN_CANCELLED ||
	    ((ack->result == SPF_SCAN_APPLIED) != (ack->first_visit != UINT64_MAX)))
		return -EINVAL;
	return 0;
}

int spf_scan_ack_encode(void *wire, size_t bytes, const struct spf_scan_ack *ack)
{
	uint8_t p[SPF_SCAN_ACK_BYTES] = { 0 };

	if (!wire || ack_validate(ack))
		return -EINVAL;
	if (bytes < sizeof(p))
		return -ENOSPC;
	header(p, MAGIC_ACK, sizeof(p), 0);
	put64(p + 16, ack->sequence); put64(p + 24, ack->source_visit);
	put64(p + 32, ack->first_visit); put64(p + 40, ack->received_counter);
	put64(p + 48, ack->application_counter); put32(p + 56, ack->target);
	put32(p + 60, ack->result); put32(p + 64, ack->old_boost);
	put32(p + 68, ack->new_boost); put32(p + 92, crc32(p, 92));
	memcpy(wire, p, sizeof(p));
	return 0;
}

int spf_scan_ack_decode(struct spf_scan_ack *ack, const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_ack out = { 0 };
	int ret = check(p, bytes, SPF_SCAN_ACK_BYTES, MAGIC_ACK, 0);

	if (!ack)
		return -EINVAL;
	if (ret)
		return ret;
	if (!all_zero(p + 72, 20))
		return -EBADMSG;
	out.sequence = get64(p + 16); out.source_visit = get64(p + 24);
	out.first_visit = get64(p + 32); out.received_counter = get64(p + 40);
	out.application_counter = get64(p + 48); out.target = get32(p + 56);
	out.result = get32(p + 60); out.old_boost = get32(p + 64);
	out.new_boost = get32(p + 68);
	if (ack_validate(&out))
		return -EBADMSG;
	*ack = out;
	return 0;
}

static int terminal_validate(const struct spf_scan_terminal *terminal)
{
	uint64_t remaining;

	if (!terminal || !terminal->session || !terminal->generation ||
	    (terminal->protocol_version && !spf_scan_uses_bank(terminal->protocol_version)) ||
	    terminal->restore_before > terminal->restore_after ||
	    terminal->state < SPF_SCAN_TERMINAL_COMPLETED ||
	    terminal->state > SPF_SCAN_TERMINAL_FAILED ||
	    (terminal->state == SPF_SCAN_TERMINAL_COMPLETED && terminal->error) ||
	    (terminal->state == SPF_SCAN_TERMINAL_COMPLETED &&
	     terminal->restore_before < terminal->final_counter) ||
	    (terminal->state == SPF_SCAN_TERMINAL_FAILED && terminal->error >= 0) ||
	    terminal->flags != SPF_SCAN_TERMINAL_FLAGS ||
	    terminal->delivered > terminal->planned)
		return -EINVAL;
	remaining = terminal->planned - terminal->delivered;
	if (terminal->skipped > remaining)
		return -EINVAL;
	remaining -= terminal->skipped;
	if (terminal->invalid > remaining)
		return -EINVAL;
	remaining -= terminal->invalid;
	if (terminal->cancelled != remaining)
		return -EINVAL;
	return 0;
}

int spf_scan_terminal_encode(void *wire, size_t bytes,
			     const struct spf_scan_terminal *terminal)
{
	uint8_t p[SPF_SCAN_TERMINAL_BYTES] = { 0 };

	if (!wire || terminal_validate(terminal))
		return -EINVAL;
	if (bytes < sizeof(p))
		return -ENOSPC;
	header(p, MAGIC_TERMINAL, sizeof(p), terminal->flags);
	if (spf_scan_uses_bank(terminal->protocol_version)) rate_header(p, terminal->protocol_version);
	put64(p + 16, terminal->session); put64(p + 24, terminal->generation);
	put64(p + 32, terminal->final_counter); put64(p + 40, terminal->restore_before);
	put64(p + 48, terminal->restore_after); put64(p + 56, terminal->planned);
	put64(p + 64, terminal->delivered); put64(p + 72, terminal->skipped);
	put64(p + 80, terminal->invalid); put64(p + 88, terminal->cancelled);
	put64(p + 96, terminal->iq_bytes); put32(p + 104, terminal->state);
	put32(p + 108, terminal->reason); put32(p + 112, (uint32_t)terminal->error);
	put32(p + 116, terminal->flags); put32(p + 124, crc32(p, 124));
	memcpy(wire, p, sizeof(p));
	return 0;
}

int spf_scan_terminal_decode(struct spf_scan_terminal *terminal,
			     const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_scan_terminal out = { 0 };
	int ret;

	if (!terminal)
		return -EINVAL;
	if (!p || bytes != SPF_SCAN_TERMINAL_BYTES)
		return !p ? -EINVAL : -EMSGSIZE;
	ret = check(p, bytes, SPF_SCAN_TERMINAL_BYTES, MAGIC_TERMINAL, get32(p + 12));
	if (ret)
		return ret;
	if (get32(p + 120))
		return -EBADMSG;
	out.protocol_version = spf_scan_uses_bank(p[4]) ? p[4] : 0;
	out.session = get64(p + 16); out.generation = get64(p + 24);
	out.final_counter = get64(p + 32); out.restore_before = get64(p + 40);
	out.restore_after = get64(p + 48); out.planned = get64(p + 56);
	out.delivered = get64(p + 64); out.skipped = get64(p + 72);
	out.invalid = get64(p + 80); out.cancelled = get64(p + 88);
	out.iq_bytes = get64(p + 96); out.state = get32(p + 104);
	out.reason = get32(p + 108); out.error = (int32_t)get32(p + 112);
	out.flags = get32(p + 116);
	if (out.flags != get32(p + 12) || terminal_validate(&out))
		return -EBADMSG;
	*terminal = out;
	return 0;
}
