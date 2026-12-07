/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "spf-scan-session.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* Exercise the public session/adapter interfaces. The mock behaves like the
 * owner UAPI, including immutable original CRCs and mutable post-ALC CRCs. */
static uint64_t now, generations[8];
static uint32_t mappings[8];
static struct adi_rx_counter_bank_profile bank_profiles[48];
static unsigned bank_count;
static unsigned fault, acquired, released, calls;
static uint32_t acquired_scan_mask;
static uint8_t iq[600000 * 8];
static const char *fixture_directory;

static void fixture(const char *name, const void *wire, size_t bytes)
{
	char path[1024];
	FILE *file;
	if (!fixture_directory) return;
	assert(snprintf(path,sizeof(path),"%s/%s.bin",fixture_directory,name)<(int)sizeof(path));
	file=fopen(path,"wb"); assert(file);
	assert(fwrite(wire,1,bytes,file)==bytes); assert(!fclose(file));
}

static uint32_t crc32(const uint8_t *p, size_t bytes)
{
	uint32_t crc = UINT32_MAX;
	for (size_t i = 0; i < bytes; i++) {
		crc ^= p[i];
		for (unsigned bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1));
	}
	return ~crc;
}

static int mock_ioctl(int fd, unsigned long request, void *argument)
{
	assert(fd == 31);
	if (request == ADI_RX_COUNTER_IOC_DIAG_CONTEXT || request == ADI_RX_COUNTER_IOC_GET_DIAGNOSTICS) {
		errno = ENOTTY; return -1;
	}
	if (request == ADI_RX_COUNTER_IOC_GET_SCAN_CAPS) {
		struct adi_rx_counter_scan_caps *c = argument;
		*c = (struct adi_rx_counter_scan_caps){.magic=ADI_RX_COUNTER_MAGIC,
			.version=1,.size=sizeof(*c),.features=ADI_RX_COUNTER_SCAN_FEATURES,
			.maximum_profiles=8,.source_counter_bits=32,.frequency_resolution_hz=2};
		return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_GET_BANK_CAPS || request == ADI_RX_COUNTER_IOC_GET_BANK_CAPS_V2) {
		bool variable = request == ADI_RX_COUNTER_IOC_GET_BANK_CAPS_V2;
		struct adi_rx_counter_bank_caps *c = argument;
		if (fault == 1) { errno = ENOTTY; return -1; }
		*c = (struct adi_rx_counter_bank_caps){.magic=ADI_RX_COUNTER_MAGIC,
			.version=variable ? 2 : 1,.size=sizeof(*c),.features=ADI_RX_COUNTER_BANK_FEATURES,
			.maximum_targets=variable ? 48 : 24,.maximum_profiles=8,.profile_bytes=16,.source_counter_bits=32};
		return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_ACQUIRE) {
		acquired_scan_mask = ((struct adi_rx_counter_request *)argument)->scan_mask;
		acquired++;
		return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_CONFIGURE_BANK || request == ADI_RX_COUNTER_IOC_CONFIGURE_BANK_V2) {
		if (request == ADI_RX_COUNTER_IOC_CONFIGURE_BANK) {
			const struct adi_rx_counter_bank_config *bank = argument;
			assert(bank->version == 1 && bank->size == sizeof(*bank) && bank->target_count == 24);
			bank_count = bank->target_count;
			memcpy(bank_profiles, bank->profiles, sizeof(bank->profiles));
		} else {
			const struct adi_rx_counter_bank_config_v2 *bank = argument;
			const struct adi_rx_counter_bank_profile zero = { 0 };
			assert(bank->version == 2 && bank->size == sizeof(*bank));
			bank_count = bank->target_count;
			assert(bank_count > 0 && bank_count <= 48);
			memcpy(bank_profiles, bank->profiles, sizeof(bank->profiles));
			for (unsigned i = bank_count; i < 48; i++)
				assert(!memcmp(&bank_profiles[i], &zero, sizeof(zero)));
		}
		for (unsigned i = 0; i < bank_count; i++)
			assert(bank_profiles[i].crc32 == crc32(bank_profiles[i].values, 16));
		for (unsigned i = 0; i < 8; i++) {
			generations[i] = i < bank_count ? 1 : 0;
			mappings[i] = i < bank_count ? i : UINT32_MAX;
		}
		return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_REPLACE_RECALL) {
		struct adi_rx_counter_bank_recall *r = argument;
		uint32_t t = r->logical_target, p = r->profile;
		calls++;
		assert(t<bank_count && p==t%8 && r->expected_generation==generations[p]);
		assert(r->requested_frequency_hz==bank_profiles[t].frequency_hz);
		if (fault==2 || fault==3 || fault==7) {
			errno = fault==2 ? EIO : fault==3 ? ESTALE : ETIMEDOUT; return -1;
		}
		if (mappings[p]!=t) { generations[p]++; mappings[p]=t; }
		r->slot_generation=generations[p];
		r->frequency_hz=bank_profiles[t].frequency_hz + (fault==4 ? 1000000 : 0);
		r->profile_identity_crc32=bank_profiles[t].crc32 ^ (fault==5 ? 1 : 0);
		r->profile_crc32=bank_profiles[t].crc32 ^ UINT32_C(0x1234);
		if (fault==6) r->slot_generation++;
		r->counter_before=(uint32_t)(now+100);
		r->load_after=(uint32_t)(now+400);
		r->recall_before=(uint32_t)(now+500);
		r->counter_after=(uint32_t)(now+1000);
		return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_SCAN_SNAPSHOT) {
		((struct adi_rx_counter_scan_snapshot *)argument)->counter=(uint32_t)now; return 0;
	}
	if (request == ADI_RX_COUNTER_IOC_RELEASE_SCAN) {
		struct adi_rx_counter_scan_release *r = argument;
		r->frequency_hz=915000000; r->counter_before=(uint32_t)(now+10);
		r->counter_after=(uint32_t)(now+20); released++; return 0;
	}
	assert(!"unexpected ioctl"); return -1;
}

static int release_block(void *ctx, uintptr_t token)
{
	(void)ctx; assert(token); return 0;
}

static struct spf_scan_setup ordered_setup(unsigned version, unsigned count)
{
	struct spf_scan_setup s = {.protocol_version=version,.session=1,.generation=2,.seed=3,
		.source_rate_hz=10000000,.analog_bandwidth_hz=8000000,.duration_ms=0,
		.dwell_ms=20,.transition_budget_ms=20,.maximum_revisit_ms=3000,
		.feedback_age_ms=1000,.application_delay_ms=1000,.decay_ms=5000,.maximum_boost=1,
		.maximum_queue_bytes=200000000,.maximum_queue_age_ms=10000,.maximum_queue_visits=64,
		.target_count=count,.rx_mask=3,.format=1,.flags=1};
	memset(s.analysis_digest,0x47,32);
	for (unsigned i=0;i<count;i++) {
		s.targets[i]=(struct spf_scan_target){.channel=i,.profile=i%8,
			.frequency_hz=1081328125U+i*15000000U,.baseline_weight=1,
			.dwell_ms = version == 8 ? 20 : 0};
		for (unsigned j=0;j<16;j++) s.targets[i].profile_values[j]=(uint8_t)(i*17+j);
		s.targets[i].profile_crc32=crc32(s.targets[i].profile_values,16);
	}
	return s;
}

static struct spf_scan_setup setup(void)
{
	return ordered_setup(6, 24);
}

static struct spf_scan_session_runtime runtime(void)
{
	return (struct spf_scan_session_runtime){.block_count=64,.headroom_blocks=2,
		.block_samples=600000,.bytes_per_sample=8,.drain_bytes_per_second=1000000000,
		.release_block=release_block};
}

static void topology_capabilities(void)
{
	const uint16_t either[] = {0, 1, 2, 5, 0x105};
	const uint16_t dual[] = {3, 4, 6, 7, 8};
	uint32_t rx_mask = 0;
	for (unsigned i = 0; i < sizeof(either)/sizeof(either[0]); ++i) {
		assert(!spf_scan_capability_rx_mask(either[i], 3, &rx_mask) && rx_mask == SPF_SCAN_RX1);
		assert(!spf_scan_capability_rx_mask(either[i], 15, &rx_mask) && rx_mask == SPF_SCAN_RX1_RX2);
	}
	for (unsigned i = 0; i < sizeof(dual)/sizeof(dual[0]); ++i) {
		assert(spf_scan_capability_rx_mask(dual[i], 3, &rx_mask) == -EOPNOTSUPP);
		assert(!spf_scan_capability_rx_mask(dual[i], 15, &rx_mask) && rx_mask == SPF_SCAN_RX1_RX2);
	}
	assert(!spf_scan_capability_rx_mask(SPF_SCAN_TARGET_DWELL_RX1_CAPS, 3, &rx_mask) && rx_mask == SPF_SCAN_RX1);
	assert(!spf_scan_capability_rx_mask(SPF_SCAN_TARGET_DWELL_RX1_CAPS, 15, &rx_mask) && rx_mask == SPF_SCAN_RX1);
	assert(spf_scan_capability_rx_mask(SPF_SCAN_TARGET_DWELL_RX1_CAPS, 7, &rx_mask) == -EOPNOTSUPP);
	struct spf_scan_caps caps;
	uint8_t wire[SPF_SCAN_CAPS_BYTES];
	spf_scan_caps_default(&caps);
	caps.rx_mask = SPF_SCAN_RX1;
	assert(!spf_scan_caps_encode(wire,sizeof(wire),&caps));
	assert(!spf_scan_caps_decode(&caps,wire,sizeof(wire)) && caps.rx_mask == SPF_SCAN_RX1);
	caps.protocol_version = 5;
	caps.rate_mask = SPF_SCAN_RATE_MASK_CONTINUOUS;
	caps.minimum_dwell_ms = caps.maximum_dwell_ms = 20;
	caps.maximum_duration_ms = 0;
	assert(!spf_scan_caps_encode(wire,sizeof(wire),&caps));
	assert(!spf_scan_caps_decode(&caps,wire,sizeof(wire)) && caps.rx_mask == SPF_SCAN_RX1);
	fixture("caps5rx1",wire,sizeof(wire));
}

static void protocol(void)
{
	struct spf_scan_setup s=setup(), decoded;
	struct spf_scan_caps caps, caps_out;
	uint8_t wire[SPF_SCAN_POSITION_SETUP_BYTES];
	assert(!spf_scan_setup_encode(wire,sizeof(wire),&s));
	fixture("setup6",wire,1120);
	assert(wire[4]==6 && wire[6]==0x60 && wire[7]==4);
	assert(!spf_scan_setup_decode(&decoded,wire,sizeof(wire)));
	assert(!memcmp(&s,&decoded,sizeof(s)));
	for (unsigned i=0;i<sizeof(wire);i++) {
		wire[i]^=1; assert(spf_scan_setup_decode(&decoded,wire,sizeof(wire))); wire[i]^=1;
	}
	s.targets[8].profile_values[3]^=1; assert(spf_scan_setup_validate(&s));
	s=setup(); s.targets[8].profile=1; assert(spf_scan_setup_validate(&s));
	s=setup(); s.target_count=8; assert(spf_scan_setup_validate(&s));
	s=setup(); s.protocol_version=5; assert(spf_scan_setup_validate(&s));
	spf_scan_caps_default(&caps); caps.protocol_version=6; caps.rate_mask=SPF_SCAN_RATE_10M;
	caps.maximum_targets=24; caps.minimum_dwell_ms=caps.maximum_dwell_ms=20; caps.maximum_duration_ms=0;
	assert(!spf_scan_caps_encode(wire,sizeof(wire),&caps));
	fixture("caps6",wire,96);
	assert(!spf_scan_caps_decode(&caps_out,wire,96));
	assert(caps_out.maximum_targets==24 && caps_out.maximum_fastlock_profiles==8);
}

static void check_output(struct spf_scan_session *session, uint64_t visit)
{
	struct spf_scan_session_output out;
	struct spf_scan_visit_record decoded;
	uint8_t wire[SPF_SCAN_POSITION_VISIT_BYTES];
	assert(!spf_scan_session_take_output(session,&out));
	assert(out.record.visit==visit && out.record.target==visit%24 && out.record.profile==visit%8);
	assert(out.record.slot_generation==1+(visit>=8 ? (visit-8)/8+1 : 0));
	assert(out.record.profile_identity_crc32==bank_profiles[visit%24].crc32);
	assert(out.record.profile_crc32==(out.record.profile_identity_crc32^UINT32_C(0x1234)));
	assert(out.record.frequency_hz==out.record.verified_frequency_hz);
	assert(out.record.valid_end-out.record.valid_start==200000 && out.record.iq_bytes==1600000);
	assert(out.record.valid_start-out.record.transition_after>=200000);
	assert(out.record.valid_start-out.record.selection_counter>=200000);
	assert(out.record.load_after-out.record.transition_before==300);
	assert(out.record.transition_after-out.record.recall_before==500);
	assert(!spf_scan_visit_encode(wire,sizeof(wire),&out.record));
	if (visit==23) fixture("visit6",wire,224);
	assert(!spf_scan_visit_decode(&decoded,wire,sizeof(wire)));
	assert(decoded.sweep==visit/24 && decoded.rx_mask==3 && decoded.analysis_digest[0]==0x47);
	if (visit==0) {
		/* A delayed reader sees the acquired generation although slot0 has
		 * already held logical8,16 and0 again. */
		assert(generations[0]>=4 && out.record.slot_generation==1);
		for (unsigned i=0;i<sizeof(wire);i++) {
			wire[i]^=1; assert(spf_scan_visit_decode(&decoded,wire,sizeof(wire))); wire[i]^=1;
		}
		out.record.target=1; assert(spf_scan_visit_encode(wire,sizeof(wire),&out.record));
	}
	assert(!spf_scan_session_complete_output(session,visit));
}

static void wrap_and_delayed_readers(void)
{
	struct spf_scan_setup s=setup();
	struct spf_scan_session_runtime r=runtime();
	struct spf_scan_session *session;
	struct spf_scan_choice choice;
	struct spf_scan_radio radio;
	struct spf_scan_terminal terminal, decoded;
	struct spf_scan_control query={.request=9,.session=1,.generation=2,.flags=1,.protocol_version=6};
	struct spf_scan_status status;
	uint8_t wire[128];
	uint64_t next=0;
	fault=0; now=UINT64_C(0xffff0000); calls=0;
	assert(!spf_scan_radio_init(&radio,31,mock_ioctl));
	assert(!spf_scan_session_create(&session,&s,&r,&radio,now));
	assert(!spf_scan_session_schedule(session,now,now,&choice));
	for (uint64_t visit=0;visit<10000;visit++) {
		assert(choice.visit==visit && choice.target==visit%24);
		assert(!spf_scan_session_feed(session,(uintptr_t)(visit+1),iq,now,600000));
		now+=600000;
		if (visit==9999) assert(!spf_scan_session_stop(session,now));
		else assert(!spf_scan_session_schedule(session,now,now,&choice));
		if (visit>=24) while (next<=visit) check_output(session,next++);
		assert(!spf_scan_session_status(session,&query,&status));
		assert(status.sweep==status.planned/24);
		if (visit==24) {
			assert(!spf_scan_status_encode(wire,sizeof(wire),&status));
			fixture("status6",wire,128);
			assert(!spf_scan_control_encode(wire,sizeof(wire),&query));
			fixture("control6",wire,48);
		}
	}
	assert(calls==10000);
	assert(!spf_scan_session_terminal(session,&terminal));
	assert(terminal.protocol_version==6 && terminal.planned==10000 && terminal.delivered==10000);
	assert(terminal.iq_bytes==UINT64_C(16000000000) && !terminal.invalid && !terminal.cancelled);
	assert(!spf_scan_terminal_encode(wire,sizeof(wire),&terminal) && wire[4]==6);
	fixture("terminal6",wire,128);
	assert(!spf_scan_terminal_decode(&decoded,wire,sizeof(wire)) && decoded.protocol_version==6);
	assert(!spf_scan_session_destroy(session));
}

static void failures_and_cleanup(unsigned version)
{
	for (unsigned f=1;f<=7;f++) {
		struct spf_scan_setup s=ordered_setup(version, version >= 7 ? 48 : 24);
		struct spf_scan_session_runtime r=runtime();
		struct spf_scan_session *session=NULL;
		struct spf_scan_radio radio;
		struct spf_scan_choice choice;
		struct spf_scan_session_output out;
		struct spf_scan_terminal terminal;
		uint8_t wire[SPF_SCAN_TARGET_DWELL_VISIT_BYTES];
		unsigned before=acquired, restored=released;
		now=UINT64_C(0x1ffff0000); fault=f;
		assert(!spf_scan_radio_init(&radio,31,mock_ioctl));
		if (f==1) {
			assert(spf_scan_session_create(&session,&s,&r,&radio,now)==-ENOTTY);
			assert(acquired==before && released==restored); continue;
		}
		assert(!spf_scan_session_create(&session,&s,&r,&radio,now));
		assert(spf_scan_session_schedule(session,now,now,&choice)<0);
		assert(released==restored+1 && radio.slot_generation[0]==1);
		assert(!spf_scan_session_take_output(session,&out));
		assert(out.record.result==SPF_VISIT_CANCELLED && !out.record.iq_bytes);
		assert(!spf_scan_visit_encode(wire,sizeof(wire),&out.record));
		assert(!spf_scan_session_complete_output(session,0));
		assert(!spf_scan_session_terminal(session,&terminal));
		assert(terminal.planned==1 && terminal.cancelled==1 && terminal.error<0 && terminal.flags==1);
		assert(!spf_scan_session_destroy(session));
	}
	fault=0;
}

static void cancellation_and_pressure(unsigned version, uint32_t rx_mask)
{
	for (unsigned mode=0;mode<3;mode++) {
		struct spf_scan_setup s=ordered_setup(version, version >= 7 ? 48 : 24);
		struct spf_scan_session_runtime r=runtime();
		struct spf_scan_session *session;
		struct spf_scan_radio radio;
		struct spf_scan_choice choice;
		struct spf_scan_session_output out;
		struct spf_scan_terminal terminal;
		uint8_t wire[SPF_SCAN_TARGET_DWELL_VISIT_BYTES];
		s.rx_mask = rx_mask;
		r.bytes_per_sample = rx_mask == SPF_SCAN_RX1 ? 4 : 8;
		now=UINT64_C(0x1ffff0000); fault=0;
		if (version == 8 && mode != 2) {
			s.targets[0].dwell_ms = s.dwell_ms = 100;
			s.maximum_revisit_ms = 10000;
		}
		if (mode==2) s.maximum_queue_visits=1;
		if (mode==1) r.block_samples=100000;
		assert(!spf_scan_radio_init(&radio,31,mock_ioctl));
		assert(!spf_scan_session_create(&session,&s,&r,&radio,now));
		assert(!spf_scan_session_schedule(session,now,now,&choice));
		if (mode==0) {
			/* Cancellation during the guard retains an explicit empty visit. */
			now+=100000;
			assert(!spf_scan_session_cancel(session,now));
		} else if (mode==1) {
			/* Cancellation after half a valid dwell preserves acquired IQ. */
			for (unsigned i=0;i<3;i++)
				assert(!spf_scan_session_feed(session,i+1,iq,now+i*100000,100000));
			now+=300000;
			assert(!spf_scan_session_cancel(session,now));
		} else {
			assert(!spf_scan_session_feed(session,1,iq,now,600000));
			now+=600000;
			assert(spf_scan_session_schedule(session,now,now,&choice)==-ENOSPC);
		}
		assert(!spf_scan_session_take_output(session,&out));
		assert(out.record.visit==0);
		if (version == 8) assert(out.record.dwell_ms == s.targets[0].dwell_ms);
		assert(out.record.rx_mask == rx_mask);
		assert(out.record.iq_bytes == (mode == 0 ? 0U : mode == 1 ? 99000U : 200000U) * r.bytes_per_sample);
		assert(!spf_scan_visit_encode(wire,sizeof(wire),&out.record));
		assert(!spf_scan_session_complete_output(session,0));
		if (mode==2) {
			assert(!spf_scan_session_take_output(session,&out));
			assert(out.record.visit==1 && out.record.result==SPF_VISIT_SKIP_CAPACITY && !out.record.iq_bytes);
			assert(!spf_scan_visit_encode(wire,sizeof(wire),&out.record));
			assert(!spf_scan_session_complete_output(session,1));
		}
		assert(!spf_scan_session_terminal(session,&terminal));
		assert(terminal.flags==1 && terminal.planned==(mode==2 ? 2U : 1U));
		assert(terminal.state==(mode==2 ? SPF_SCAN_TERMINAL_FAILED : SPF_SCAN_TERMINAL_CANCELLED));
		assert(terminal.delivered==(mode==2 ? 1U : 0U) && terminal.skipped==(mode==2 ? 1U : 0U));
		assert(!spf_scan_session_destroy(session));
	}
}

static void variable_round_robin(unsigned count)
{
	struct spf_scan_setup s = ordered_setup(7, count), decoded_setup;
	struct spf_scan_session_runtime r = runtime();
	struct spf_scan_session *session;
	struct spf_scan_radio radio;
	struct spf_scan_choice choice;
	struct spf_scan_session_output output;
	struct spf_scan_visit_record decoded;
	struct spf_scan_status status;
	struct spf_scan_control query = {.request=9, .session=1, .generation=2, .flags=1, .protocol_version=7};
	struct spf_scan_terminal terminal;
	uint8_t setup_wire[SPF_SCAN_VARIABLE_SETUP_BYTES], wire[SPF_SCAN_VARIABLE_VISIT_BYTES];
	uint32_t expected_target[8];
	uint64_t expected_generation[8];

	assert(!spf_scan_setup_encode(setup_wire, sizeof(setup_wire), &s));
	assert(!spf_scan_setup_decode(&decoded_setup, setup_wire, sizeof(setup_wire)));
	assert(decoded_setup.protocol_version == 7 && decoded_setup.target_count == count);
	if (count == 48) fixture("setup7", setup_wire, sizeof(setup_wire));
	if (count < 48) {
		s.targets[count].frequency_hz = 1;
		assert(spf_scan_setup_validate(&s));
		s.targets[count].frequency_hz = 0;
	}
	for (unsigned i = 0; i < 8; i++) {
		expected_target[i] = i;
		expected_generation[i] = 1;
	}
	now = UINT64_C(0xffff0000);
	fault = 0;
	assert(!spf_scan_radio_init(&radio, 31, mock_ioctl));
	assert(!spf_scan_session_create(&session, &s, &r, &radio, now));
	assert(radio.bank_count == count);
	assert(!spf_scan_session_schedule(session, now, now, &choice));
	query.protocol_version = 6;
	assert(spf_scan_session_status(session, &query, &status) == -ESTALE);
	query.protocol_version = 7;
	for (unsigned visit = 0; visit < 2 * count + 1; visit++) {
		unsigned target = visit % count, slot = target % 8;
		assert(choice.target == target && choice.eligible_mask == (UINT64_C(1) << target));
		if (expected_target[slot] != target) {
			expected_target[slot] = target;
			expected_generation[slot]++;
		}
		assert(!spf_scan_session_feed(session, visit + 1, iq, now, 600000));
		now += 600000;
		if (visit == 2 * count)
			assert(!spf_scan_session_stop(session, now));
		else
			assert(!spf_scan_session_schedule(session, now, now, &choice));
		assert(!spf_scan_session_take_output(session, &output));
		assert(!spf_scan_visit_encode(wire, sizeof(wire), &output.record));
		assert(!spf_scan_visit_decode(&decoded, wire, sizeof(wire)));
		assert(decoded.target_count == count && decoded.target == target && decoded.profile == slot);
		assert(decoded.slot_generation == expected_generation[slot] && decoded.sweep == visit / count);
		assert(decoded.eligible_mask == (UINT64_C(1) << target));
		assert(decoded.frequency_hz == decoded.verified_frequency_hz && decoded.frequency_hz == s.targets[target].frequency_hz);
		assert(decoded.valid_end - decoded.valid_start == 200000 && decoded.iq_bytes == 1600000);
		assert(decoded.valid_start - decoded.transition_after >= 200000);
		if (count == 48 && visit == 47) {
			fixture("visit7", wire, sizeof(wire));
			decoded.target_count = 47;
			assert(spf_scan_visit_encode(wire, sizeof(wire), &decoded));
			decoded.target_count = 48;
			decoded.eligible_mask = 1;
			assert(spf_scan_visit_encode(wire, sizeof(wire), &decoded));
		}
		assert(!spf_scan_session_complete_output(session, visit));
		assert(!spf_scan_session_status(session, &query, &status));
		assert(status.sweep == status.planned / count);
	}
	assert(!spf_scan_session_terminal(session, &terminal));
	assert(terminal.protocol_version == 7 && terminal.delivered == 2 * count + 1 && terminal.flags == 1);
	assert(!spf_scan_terminal_encode(wire, sizeof(wire), &terminal));
	if (count == 48) fixture("terminal7", wire, SPF_SCAN_TERMINAL_BYTES);
	assert(!spf_scan_session_destroy(session));
}

/* Sample-exact windows across non-aligned 200k DMA refills, including wrap,
 * back-to-back unequal dwells and equal IFs at distinct plan indices. */
static void target_dwells(unsigned count, bool all_long, uint32_t rx_mask)
{
	struct spf_scan_setup setup = ordered_setup(8, count), decoded;
	struct spf_scan_session_runtime r = runtime();
	struct spf_scan_session *session;
	struct spf_scan_radio radio;
	struct spf_scan_choice choice;
	struct spf_scan_session_output output;
	struct spf_scan_control query = {.request=9,.session=1,.generation=2,.flags=1,.protocol_version=8};
	struct spf_scan_status status;
	struct spf_scan_terminal terminal;
	struct spf_scan_caps caps;
	struct spf_scan_visit_record visit;
	uint8_t setup_wire[SPF_SCAN_TARGET_DWELL_SETUP_BYTES], wire[SPF_SCAN_TARGET_DWELL_VISIT_BYTES];
	uint32_t sum_ms = 0;
	uintptr_t token = 1;
	uint64_t iq_bytes = 0;

	setup.rx_mask = rx_mask;
	r.bytes_per_sample = rx_mask == SPF_SCAN_RX1 ? 4 : 8;
	spf_scan_caps_default(&caps);
	caps.rx_mask = rx_mask;
	caps.protocol_version = 8;
	caps.rate_mask = SPF_SCAN_RATE_10M;
	caps.maximum_targets = 48;
	caps.minimum_dwell_ms = 20;
	caps.maximum_dwell_ms = 100;
	caps.maximum_duration_ms = 0;
	assert(!spf_scan_caps_encode(wire,sizeof(wire),&caps));
	assert(!spf_scan_caps_decode(&caps,wire,SPF_SCAN_CAPS_BYTES));
	assert(caps.rx_mask == rx_mask);
	fixture(rx_mask == SPF_SCAN_RX1 ? "caps8rx1" : "caps8",wire,SPF_SCAN_CAPS_BYTES);
	for (unsigned i = 0; i < count; ++i) {
		unsigned dwell = all_long || (i & 1) ? 100 : 20;
		if (!all_long && i == 2) dwell = 37;
		if (i == 1) setup.targets[i].frequency_hz = setup.targets[0].frequency_hz;
		setup.targets[i].dwell_ms = dwell;
		if (dwell > setup.dwell_ms) setup.dwell_ms = dwell;
		sum_ms += dwell + 20;
	}
	setup.maximum_revisit_ms = sum_ms;
	assert(!spf_scan_setup_validate(&setup));
	setup.maximum_revisit_ms--;
	assert(spf_scan_setup_validate(&setup) == -ERANGE);
	setup.maximum_revisit_ms = 10000;
	assert(!spf_scan_setup_encode(setup_wire,sizeof(setup_wire),&setup));
	assert(!spf_scan_setup_decode(&decoded,setup_wire,sizeof(setup_wire)));
	assert(decoded.dwell_ms == setup.dwell_ms && decoded.targets[count-1].dwell_ms == setup.targets[count-1].dwell_ms);
	if (count == 48 && !all_long) fixture(rx_mask == SPF_SCAN_RX1 ? "setup8rx1" : "setup8",setup_wire,sizeof(setup_wire));
	setup.targets[0].dwell_ms = 101;
	assert(spf_scan_setup_validate(&setup));
	setup.targets[0].dwell_ms = 19;
	assert(spf_scan_setup_validate(&setup));
	setup = decoded;
	setup.dwell_ms++;
	assert(spf_scan_setup_validate(&setup));
	setup = decoded;

	r.block_samples = 200000;
	r.block_count = 16;
	now = UINT64_C(0xffff0000);
	fault = 0;
	assert(!spf_scan_radio_init(&radio,31,mock_ioctl));
	if (setup.dwell_ms == 100) {
		r.block_count = r.headroom_blocks + 5;
		assert(spf_scan_session_create(&session,&setup,&r,&radio,now) == -ENOSPC);
		r.block_count = 16;
		setup.maximum_queue_bytes = 1000000U * r.bytes_per_sample - 1;
		assert(spf_scan_session_create(&session,&setup,&r,&radio,now) == -ENOSPC);
		setup.maximum_queue_bytes = 200000000;
	}
	struct spf_scan_session_runtime mismatched = r;
	mismatched.bytes_per_sample = r.bytes_per_sample == 4 ? 8 : 4;
	assert(spf_scan_session_create(&session,&setup,&mismatched,&radio,now) == -EINVAL);
	assert(!spf_scan_session_create(&session,&setup,&r,&radio,now));
	assert(acquired_scan_mask == (rx_mask == SPF_SCAN_RX1 ?
		ADI_RX_COUNTER_SCAN_MASK_RX1 : ADI_RX_COUNTER_SCAN_MASK_RX1_RX2));
	assert(!spf_scan_session_schedule(session,now,now,&choice));
	for (unsigned v = 0; v < count * 2; ++v) {
		const unsigned target = v % count, ms = setup.targets[target].dwell_ms;
		uint64_t boundary, bytes = 0;
		assert(choice.target == target && choice.dwell_ms == ms);
		assert(!spf_scan_session_next_boundary(session,&boundary));
		while (now < boundary) {
			assert(!spf_scan_session_feed(session,token++,iq,now,r.block_samples));
			now += r.block_samples;
		}
		if (v + 1 == count * 2)
			assert(!spf_scan_session_stop(session,now));
		else
			assert(!spf_scan_session_schedule(session,now,now,&choice));
		assert(!spf_scan_session_take_output(session,&output));
		assert(!spf_scan_visit_encode(wire,sizeof(wire),&output.record));
		assert(!spf_scan_visit_decode(&visit,wire,sizeof(wire)));
		assert(visit.target == target && visit.result == SPF_VISIT_COMPLETE && visit.dwell_ms == ms);
		assert(visit.valid_end == boundary && visit.valid_end - visit.valid_start == 10000U * ms);
		assert(visit.valid_start - visit.transition_after >= 200000 && !visit.missing_samples_before);
		assert(visit.rx_mask == rx_mask && visit.iq_bytes == 10000U * r.bytes_per_sample * ms);
		visit.rx_mask ^= 2;
		assert(spf_scan_visit_encode(wire,sizeof(wire),&visit));
		visit.rx_mask = rx_mask;
		if (ms == 100) assert(output.slice_count == 6);
		for (unsigned i = 0; i < output.slice_count; i++)
			bytes += output.slices[i].bytes;
		assert(bytes == visit.iq_bytes);
		iq_bytes += bytes;
		if (!all_long && count == 48 && v == 47) fixture(rx_mask == SPF_SCAN_RX1 ? "visit8rx1" : "visit8",wire,sizeof(wire));
		visit.dwell_ms += (ms == 100 ? -1 : 1);
		assert(spf_scan_visit_encode(wire,sizeof(wire),&visit));
		assert(!spf_scan_session_complete_output(session,v));
		assert(!spf_scan_session_status(session,&query,&status));
	}
	assert(!spf_scan_session_terminal(session,&terminal));
	assert(terminal.protocol_version == 8 && terminal.delivered == count * 2 && terminal.iq_bytes == iq_bytes);
	assert(!spf_scan_terminal_encode(wire,sizeof(wire),&terminal));
	if (!all_long && count == 48) fixture(rx_mask == SPF_SCAN_RX1 ? "terminal8rx1" : "terminal8",wire,SPF_SCAN_TERMINAL_BYTES);
	assert(!spf_scan_session_destroy(session));
}

int main(int argc, char **argv)
{
	if (argc==2) fixture_directory=argv[1];
	topology_capabilities(); protocol(); wrap_and_delayed_readers();
	for (unsigned version = 6; version <= 8; version++) {
		failures_and_cleanup(version);
		cancellation_and_pressure(version, SPF_SCAN_RX1_RX2);
	}
	cancellation_and_pressure(8, SPF_SCAN_RX1);
	for (unsigned count = 1; count <= 48; count++)
		variable_round_robin(count);
	for (unsigned count = 1; count <= 48; count++) {
		target_dwells(count, false, SPF_SCAN_RX1_RX2);
		target_dwells(count, false, SPF_SCAN_RX1);
	}
	target_dwells(48, true, SPF_SCAN_RX1_RX2);
	target_dwells(48, true, SPF_SCAN_RX1);
	puts("PASS: v8 target dwell 20..100ms, RX1 and dual-RX, split refills, repeated IFs, 1..48 rows, all-100 and alternating");
	struct spf_scan_setup invalid = ordered_setup(7, 1);
	invalid.rx_mask = SPF_SCAN_RX1;
	assert(spf_scan_setup_validate(&invalid) == -EINVAL);
	invalid.rx_mask = SPF_SCAN_RX1_RX2;
	invalid.target_count = 0;
	assert(spf_scan_setup_validate(&invalid));
	invalid.target_count = 49;
	assert(spf_scan_setup_validate(&invalid));
	puts("PASS: v7 1..48 plans, exact geometry, counter/slot wrap, 48-bit masks, fault and restore");
	puts("PASS: v6 profiles, 10000 ordered visits, wraps, delayed receipts, injected failures and restoration");
	return 0;
}
