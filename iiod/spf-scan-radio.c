/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spf-scan-radio.h"
#include "adi-rx-counter.h"

#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>

static int system_ioctl(int fd, unsigned long request, void *argument)
{
	return ioctl(fd, request, argument);
}

int spf_scan_radio_diag_context(struct spf_scan_radio *radio,
				uint64_t session, uint64_t visit)
{
	struct adi_rx_counter_diag_context context = {
		.magic = ADI_RX_COUNTER_MAGIC, .version = ADI_RX_COUNTER_DIAG_VERSION,
		.size = sizeof(context), .session = session, .visit = visit,
	};
	int error;
	if (radio->diagnostics_unavailable)
		return 0;
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_DIAG_CONTEXT, &context) >= 0)
		return 0;
	error = errno;
	if (error == ENOTTY) {
		radio->diagnostics_unavailable = true;
		return 0;
	}
	return -error;
}

int spf_scan_radio_diagnostics(struct spf_scan_radio *radio,
			     struct adi_rx_counter_diagnostics *result)
{
	memset(result, 0, sizeof(*result));
	if (radio->diagnostics_unavailable)
		return -ENOTTY;
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_GET_DIAGNOSTICS, result) < 0)
		return -errno;
	if (result->magic != ADI_RX_COUNTER_MAGIC ||
	    result->version != ADI_RX_COUNTER_DIAG_VERSION ||
	    result->size != sizeof(*result) || result->reserved ||
	    result->count > ADI_RX_COUNTER_DIAG_CAPACITY)
		return -EPROTO;
	return 0;
}

static bool frequency_matches(uint64_t actual, uint64_t expected)
{
	return actual >= expected ? actual - expected <= 2 : expected - actual <= 2;
}

static int extend_counter(uint64_t anchor, uint32_t low, uint64_t *extended)
{
	uint64_t candidate = (anchor & ~UINT64_C(0xffffffff)) | low;

	if (candidate < anchor) {
		if (candidate > UINT64_MAX - (UINT64_C(1) << 32))
			return -ERANGE;
		candidate += UINT64_C(1) << 32;
	}
	if (candidate - anchor > UINT32_MAX)
		return -ERANGE;
	*extended = candidate;
	return 0;
}

int spf_scan_radio_init(struct spf_scan_radio *radio, int fd,
			spf_scan_radio_ioctl_fn call_ioctl)
{
	struct adi_rx_counter_scan_caps caps = { 0 };
	int ret;

	if (!radio || fd < 0)
		return -EINVAL;
	memset(radio, 0, sizeof(*radio));
	radio->fd = fd;
	radio->call_ioctl = call_ioctl ? call_ioctl : system_ioctl;
	ret = radio->call_ioctl(fd, ADI_RX_COUNTER_IOC_GET_SCAN_CAPS, &caps);
	if (ret < 0)
		return -errno;
	if (caps.magic != ADI_RX_COUNTER_MAGIC ||
	    caps.version != ADI_RX_COUNTER_SCAN_VERSION ||
	    caps.size != sizeof(caps) ||
	    caps.features != ADI_RX_COUNTER_SCAN_FEATURES ||
	    caps.maximum_profiles != SPF_SCAN_RADIO_MAX_PROFILES ||
	    caps.source_counter_bits != 32 || caps.frequency_resolution_hz != 2 ||
	    caps.reserved[0] || caps.reserved[1])
		return -EPROTO;
	radio->features = caps.features;
	return 0;
}

int spf_scan_radio_configure(struct spf_scan_radio *radio,
			     const struct spf_scan_radio_profile *profiles,
			     size_t profile_count)
{
	struct adi_rx_counter_scan_config config = { 0 };
	size_t i;

	if (!radio || !profiles || !profile_count || !radio->acquired ||
	    profile_count > SPF_SCAN_RADIO_MAX_PROFILES || radio->configured ||
	    radio->faulted)
		return -EINVAL;
	config.magic = ADI_RX_COUNTER_MAGIC;
	config.version = ADI_RX_COUNTER_SCAN_VERSION;
	config.size = sizeof(config);
	for (i = 0; i < profile_count; i++) {
		uint32_t profile = profiles[i].profile;

		if (profile >= SPF_SCAN_RADIO_MAX_PROFILES ||
		    !profiles[i].frequency_hz || config.profile_mask & (1U << profile))
			return -EINVAL;
		config.profile_mask |= 1U << profile;
		config.profiles[profile].frequency_hz = profiles[i].frequency_hz;
		config.profiles[profile].crc32 = profiles[i].crc32;
	}
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_CONFIGURE_SCAN,
			      &config) < 0)
		return -errno;

	for (i = 0; i < SPF_SCAN_RADIO_MAX_PROFILES; i++) {
		radio->frequency_hz[i] = config.profiles[i].frequency_hz;
		radio->profile_crc32[i] = config.profiles[i].crc32;
	}
	radio->profile_mask = config.profile_mask;
	radio->configured = true;
	return 0;
}

int spf_scan_radio_acquire(struct spf_scan_radio *radio, uint32_t source_rate_hz,
			   uint32_t samples_per_block, uint32_t scan_mask)
{
	struct adi_rx_counter_request request = { 0 };

	if (!radio || radio->acquired || radio->released || !source_rate_hz ||
	    !samples_per_block || samples_per_block & 1U ||
	    (scan_mask != ADI_RX_COUNTER_SCAN_MASK_RX1 &&
	     scan_mask != ADI_RX_COUNTER_SCAN_MASK_RX1_RX2))
		return -EINVAL;
	request.magic = ADI_RX_COUNTER_MAGIC;
	request.version = ADI_RX_COUNTER_VERSION;
	request.size = sizeof(request);
	request.required_features = ADI_RX_COUNTER_FEATURES;
	request.scan_mask = scan_mask;
	request.sample_rate_hz = source_rate_hz;
	request.samples_per_channel = samples_per_block;
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_ACQUIRE,
			      &request) < 0)
		return -errno;
	radio->acquired = true;
	radio->scan_mask = scan_mask;
	radio->source_rate_hz = source_rate_hz;
	return 0;
}

int spf_scan_radio_bank_supported(struct spf_scan_radio *radio, bool variable)
{
	struct adi_rx_counter_bank_caps caps = { 0 };
	if (!radio || !radio->call_ioctl)
		return -EINVAL;
	unsigned long command = variable ? ADI_RX_COUNTER_IOC_GET_BANK_CAPS_V2 : ADI_RX_COUNTER_IOC_GET_BANK_CAPS;
	if (radio->call_ioctl(radio->fd, command, &caps) < 0)
		return -errno;
	if (caps.magic != ADI_RX_COUNTER_MAGIC || caps.version != (variable ? ADI_RX_COUNTER_BANK_VERSION_V2 : ADI_RX_COUNTER_BANK_VERSION) ||
	    caps.size != sizeof(caps) || caps.features != ADI_RX_COUNTER_BANK_FEATURES ||
	    caps.maximum_targets != (variable ? ADI_RX_COUNTER_BANK_MAX_TARGETS_V2 : ADI_RX_COUNTER_BANK_TARGETS) ||
	    caps.maximum_profiles != ADI_RX_COUNTER_BANK_PROFILES ||
	    caps.profile_bytes != 16 || caps.source_counter_bits != 32 || caps.reserved)
		return -EPROTO;
	return 0;
}

int spf_scan_radio_configure_bank(struct spf_scan_radio *radio,
	const struct spf_scan_radio_profile *profiles, size_t profile_count, bool variable)
{
	union {
		struct adi_rx_counter_bank_config fixed;
		struct adi_rx_counter_bank_config_v2 variable;
	} config = { 0 };
	struct adi_rx_counter_bank_profile *images;
	unsigned long command;
	unsigned i;
	int ret;

	if (!radio || !profiles || !radio->acquired || radio->configured ||
	    radio->faulted || radio->released || !profile_count ||
	    profile_count > ADI_RX_COUNTER_BANK_MAX_TARGETS_V2 ||
	    (!variable && profile_count != ADI_RX_COUNTER_BANK_TARGETS))
		return -EINVAL;
	ret = spf_scan_radio_bank_supported(radio, variable);
	if (ret)
		return ret;
	if (variable) {
		config.variable.magic = ADI_RX_COUNTER_MAGIC;
		config.variable.version = ADI_RX_COUNTER_BANK_VERSION_V2;
		config.variable.size = sizeof(config.variable);
		config.variable.target_count = profile_count;
		images = config.variable.profiles;
		command = ADI_RX_COUNTER_IOC_CONFIGURE_BANK_V2;
	} else {
		config.fixed.magic = ADI_RX_COUNTER_MAGIC;
		config.fixed.version = ADI_RX_COUNTER_BANK_VERSION;
		config.fixed.size = sizeof(config.fixed);
		config.fixed.target_count = profile_count;
		images = config.fixed.profiles;
		command = ADI_RX_COUNTER_IOC_CONFIGURE_BANK;
	}
	for (i = 0; i < profile_count; i++) {
		if (profiles[i].profile != i % ADI_RX_COUNTER_BANK_PROFILES)
			return -EINVAL;
		images[i].frequency_hz = profiles[i].frequency_hz;
		images[i].crc32 = profiles[i].crc32;
		memcpy(images[i].values, profiles[i].values, sizeof(images[i].values));
	}
	if (radio->call_ioctl(radio->fd, command, &config) < 0) {
		radio->faulted = true;
		return -errno;
	}
	for (i = 0; i < profile_count; i++) {
		radio->bank_frequency_hz[i] = profiles[i].frequency_hz;
		radio->bank_crc32[i] = profiles[i].crc32;
	}
	radio->profile_mask = 0;
	for (i = 0; i < profile_count && i < ADI_RX_COUNTER_BANK_PROFILES; i++) {
		radio->slot_target[i] = i;
		radio->slot_generation[i] = 1;
		radio->profile_mask |= 1U << i;
	}
	radio->bank_count = profile_count;
	radio->bank_mode = radio->configured = true;
	return 0;
}

int spf_scan_radio_recall_bank(struct spf_scan_radio *radio, uint32_t target,
	uint64_t counter_anchor, struct spf_scan_radio_receipt *receipt)
{
	struct adi_rx_counter_bank_recall recall = {
		.magic = ADI_RX_COUNTER_MAGIC, .version = ADI_RX_COUNTER_BANK_VERSION,
		.size = sizeof(recall), .logical_target = target, .profile = target % 8,
	};
	uint64_t before, load_after, recall_before, after, expected;
	uint32_t slot = target % 8;
	int ret;
	if (!radio || !receipt || target >= radio->bank_count || !radio->bank_mode ||
	    !radio->configured || radio->faulted || radio->released)
		return -EINVAL;
	if (radio->slot_generation[slot] == UINT64_MAX)
		return -EOVERFLOW;
	recall.expected_generation = radio->slot_generation[slot];
	recall.requested_frequency_hz = radio->bank_frequency_hz[target];
	expected = recall.expected_generation + (radio->slot_target[slot] != target);
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_REPLACE_RECALL, &recall) < 0) {
		radio->faulted = true;
		return -errno;
	}
	if (recall.magic != ADI_RX_COUNTER_MAGIC || recall.version != ADI_RX_COUNTER_BANK_VERSION ||
	    recall.size != sizeof(recall) || recall.logical_target != target || recall.profile != slot ||
	    recall.expected_generation != radio->slot_generation[slot] ||
	    recall.requested_frequency_hz != radio->bank_frequency_hz[target] ||
	    recall.slot_generation != expected || recall.profile_identity_crc32 != radio->bank_crc32[target] ||
	    !frequency_matches(recall.frequency_hz, radio->bank_frequency_hz[target]) ||
	    recall.reserved[0] || recall.reserved[1]) {
		radio->faulted = true;
		return -EPROTO;
	}
	ret = extend_counter(counter_anchor, recall.counter_before, &before);
	if (!ret) ret = extend_counter(before, recall.load_after, &load_after);
	if (!ret) ret = extend_counter(load_after, recall.recall_before, &recall_before);
	if (!ret) ret = extend_counter(recall_before, recall.counter_after, &after);
	if (ret || after - before > radio->source_rate_hz / 10U) {
		radio->faulted = true;
		return ret ? ret : -ETIME;
	}
	/* Publish the replacement only after every identity and timing check.
	 * The session copies this receipt into its bounded acquisition ledger. */
	radio->slot_target[slot] = target;
	radio->slot_generation[slot] = recall.slot_generation;
	*receipt = (struct spf_scan_radio_receipt) {
		.profile = slot, .frequency_hz = recall.frequency_hz,
		.profile_crc32 = recall.profile_crc32, .counter_before = before,
		.counter_after = after, .load_after = load_after, .recall_before = recall_before,
		.slot_generation = recall.slot_generation,
		.profile_identity_crc32 = recall.profile_identity_crc32,
	};
	return 0;
}

int spf_scan_radio_recall(struct spf_scan_radio *radio, uint32_t profile,
			  uint64_t counter_anchor,
			  struct spf_scan_radio_receipt *receipt)
{
	struct adi_rx_counter_scan_recall recall = { 0 };
	uint64_t before, after;
	int ret;

	if (!radio || !receipt || !radio->configured || radio->faulted ||
	    radio->released ||
	    profile >= SPF_SCAN_RADIO_MAX_PROFILES ||
	    !(radio->profile_mask & (1U << profile)))
		return -EINVAL;
	recall.magic = ADI_RX_COUNTER_MAGIC;
	recall.version = ADI_RX_COUNTER_SCAN_VERSION;
	recall.size = sizeof(recall);
	recall.profile = profile;
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_RECALL, &recall) < 0) {
		radio->faulted = true;
		return -errno;
	}
	if (!frequency_matches(recall.frequency_hz,
			       radio->frequency_hz[profile])) {
		radio->faulted = true;
		return -EPROTO;
	}
	ret = extend_counter(counter_anchor, recall.counter_before, &before);
	if (!ret)
		ret = extend_counter(before, recall.counter_after, &after);
	if (ret) {
		radio->faulted = true;
		return ret;
	}

	radio->profile_crc32[profile] = recall.profile_crc32;
	receipt->profile = profile;
	receipt->frequency_hz = recall.frequency_hz;
	receipt->profile_crc32 = recall.profile_crc32;
	receipt->counter_before = before;
	receipt->counter_after = after;
	return 0;
}

int spf_scan_radio_release(struct spf_scan_radio *radio, uint64_t counter_anchor,
			   struct spf_scan_radio_release_receipt *receipt)
{
	struct adi_rx_counter_scan_release release = { 0 };
	uint64_t before, after;
	int ret;

	if (!radio || !receipt || !radio->acquired || radio->released)
		return -EINVAL;
	release.magic = ADI_RX_COUNTER_MAGIC;
	release.version = ADI_RX_COUNTER_SCAN_VERSION;
	release.size = sizeof(release);
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_RELEASE_SCAN,
			      &release) < 0) {
		radio->faulted = true;
		return -errno;
	}
	ret = extend_counter(counter_anchor, release.counter_before, &before);
	if (!ret)
		ret = extend_counter(before, release.counter_after, &after);
	if (ret || !release.frequency_hz) {
		radio->faulted = true;
		return ret ? ret : -EPROTO;
	}
	receipt->frequency_hz = release.frequency_hz;
	receipt->counter_before = before;
	receipt->counter_after = after;
	radio->released = true;
	radio->acquired = false;
	return 0;
}

int spf_scan_radio_snapshot(struct spf_scan_radio *radio,
			    uint64_t counter_anchor, uint64_t *counter)
{
	struct adi_rx_counter_scan_snapshot snapshot = { 0 };
	int ret;

	if (!radio || !counter || !radio->configured || radio->faulted ||
	    radio->released)
		return -EINVAL;
	snapshot.magic = ADI_RX_COUNTER_MAGIC;
	snapshot.version = ADI_RX_COUNTER_SCAN_VERSION;
	snapshot.size = sizeof(snapshot);
	if (radio->call_ioctl(radio->fd, ADI_RX_COUNTER_IOC_SCAN_SNAPSHOT,
			      &snapshot) < 0) {
		radio->faulted = true;
		return -errno;
	}
	ret = extend_counter(counter_anchor, snapshot.counter, counter);
	if (ret)
		radio->faulted = true;
	return ret;
}
