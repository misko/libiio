/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "spf-processed-results.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static const uint64_t wrap = UINT64_C(0x100000000);
static struct spf_processed_record record(enum spf_processed_kind kind)
{
	return (struct spf_processed_record){.session = 0x1122, .generation = 3, .kind = kind};
}
static struct spf_processed_record caps(void)
{
	struct spf_processed_record r = record(SPF_PROC_CAPS);
	r.payload.caps = (struct spf_processed_caps){
		.boot_id = {1}, .plan_sha256 = {2}, .counter_epoch = 4, .rate_hz = SPF_PROC_RATE,
		.rx_mask = 1, .readers = 15, .metrics = {255, SPF_PROC_CFO, 0, SPF_PROC_POWER},
		.anchor_flags = SPF_PROC_MONOTONIC | SPF_PROC_UTC, .anchor_sample = wrap,
		.monotonic_before_ns = 2000, .monotonic_after_ns = 2010,
		.utc_ns = UINT64_C(1700000000000000000), .utc_uncertainty_ns = 150000
	};
	return r;
}
static struct spf_processed_record visit(void)
{
	struct spf_processed_record r = record(SPF_PROC_VISIT);
	r.payload.summary = (struct spf_processed_visit){
		.channel = 2, .target_index = 1, .reader_mask = 15,
		.flags = SPF_PROC_TUNED | SPF_PROC_ARMED,
		.requested_if_hz = 1341810376, .actual_if_hz = 1341810375,
		.load_before = wrap-2000, .load_after = wrap-1000,
		.recall_before = wrap-90, .recall_after = wrap+20,
		.guard_samples = 1200000, .dwell_samples = 1200000,
		.arm = wrap+1200020, .stop = wrap+2400020, .covered_end = wrap+2400020,
		.records = 4
	};
	return r;
}
static struct spf_processed_record sample(enum spf_processed_kind kind)
{
	const uint64_t start = visit().payload.summary.arm + 100;
	struct spf_processed_record r = record(kind);
	struct spf_processed_observation *o = &r.payload.observation;
	o->index = kind - SPF_PROC_XYZ;
	o->first = start; o->event = start+5; o->end = start+19000;
	switch (kind) {
	case SPF_PROC_XYZ:
		o->metrics = SPF_PROC_CFO | SPF_PROC_SNR | SPF_PROC_PERIOD | SPF_PROC_SLIP |
			SPF_PROC_MISSES | SPF_PROC_LOCK;
		o->lock_flags = SPF_PROC_LOCKED; o->cfo_hz = -8200; o->snr_mdb = 10123;
		o->period_q16 = (UINT64_C(80000) << 16) + 3123; o->slip_samples = -5;
		o->missed_slots = 2; o->fields.xyz.value[0] = UINT64_C(0x1234567890abcdef);
		o->fields.xyz.mask[0] = 0xfe; o->fields.xyz.mask[2] = UINT64_MAX;
		break;
	case SPF_PROC_CODE5: case SPF_PROC_D24:
		o->fields.id.value = o->fields.id.mask = kind == SPF_PROC_D24 ? 0xffff : 0x7fff;
		o->fields.id.contributing_frames = kind == SPF_PROC_D24 ? 16 : 1;
		o->fields.id.checks = SPF_PROC_MARKER_CONFIRMED;
		break;
	case SPF_PROC_EDGE:
		o->metrics = SPF_PROC_POWER; o->power_mdbfs = -64000;
		o->fields.edge.phase_q16 = (UINT64_C(71000) << 16) + 30;
		o->fields.edge.rank = 1; o->fields.edge.confirmation = 2; o->fields.edge.margin_ppm = 123450;
		break;
	default: assert(0);
	}
	return r;
}
static struct spf_processed_record terminal(void)
{
	struct spf_processed_record r = record(SPF_PROC_TERMINAL);
	uint64_t stop = visit().payload.summary.stop;
	r.payload.terminal = (struct spf_processed_terminal){.visits = 1, .records = 4,
		.final_counter = stop, .restore_before = stop+10, .restore_after = stop+2000,
		.restored = true};
	return r;
}
static void roundtrip(struct spf_processed_record r)
{
	uint8_t wire[SPF_PROC_MAX_BYTES], again[SPF_PROC_MAX_BYTES];
	struct spf_processed_record decoded;
	/* Reference CRCs from independently packing the documented layouts with
	 * Python struct.pack_into and zlib.crc32. */
	static const uint32_t golden[] = {0, 0x1b7ae07f, 0x436d8bc5, 0xefa569a0,
		0xbdaf9a41, 0x0e8b52de, 0xf0e80141, 0x9b9cacc0};
	size_t n = spf_processed_size(r.kind);
	assert(spf_processed_encode(&r,wire,n-1) == -ENOSPC);
	assert(spf_processed_encode(&r,wire,sizeof(wire)) == 0);
	assert(!memcmp(wire,"P60R",4) && wire[4]==1 && wire[5]==r.kind);
	assert(wire[6] == n && !wire[7] && wire[8]==0x22 && wire[9]==0x11);
	for (unsigned i=0; i<4; ++i)
		assert(wire[n-4+i] == (uint8_t)(golden[r.kind] >> (8*i)));
	assert(spf_processed_decode(&decoded,wire,n) == 0);
	assert(spf_processed_encode(&decoded,again,n) == 0 && !memcmp(wire,again,n));
	for (size_t i=0; i<n; ++i) {
		wire[i] ^= 1;
		assert(spf_processed_decode(&decoded,wire,n) < 0);
		wire[i] ^= 1;
		assert(spf_processed_decode(&decoded,wire,i) < 0);
	}
	if (r.kind == SPF_PROC_XYZ) {
		assert(decoded.payload.observation.period_q16 == r.payload.observation.period_q16);
		assert(decoded.payload.observation.cfo_hz == -8200 && decoded.payload.observation.slip_samples == -5);
		assert(decoded.payload.observation.fields.xyz.value[0] == UINT64_C(0x1234567890abcdef));
	}
}

static void rejects(struct spf_processed_record r)
{
	uint8_t buffer[SPF_PROC_MAX_BYTES];
	assert(spf_processed_encode(&r,buffer,sizeof(buffer)) == -EINVAL);
}
static void invalid_records(void)
{
	struct spf_processed_record r = caps();
	r.payload.caps.anchor_flags = SPF_PROC_UTC; rejects(r);
	r = caps(); r.payload.caps.readers ^= SPF_PROC_READER(SPF_PROC_EDGE); rejects(r);
	r = visit(); r.payload.summary.actual_if_hz += 10; rejects(r);
	r = visit(); r.payload.summary.load_after = r.payload.summary.recall_after; rejects(r);
	r = visit(); r.payload.summary.arm--; rejects(r);
	r = visit(); r.payload.summary.covered_end--; rejects(r);
	r = visit(); r.payload.summary.flags &= ~SPF_PROC_TUNED; rejects(r);
	r = sample(SPF_PROC_CODE5); r.payload.observation.fields.id.mask = UINT16_MAX; rejects(r);
	r = sample(SPF_PROC_D24); r.payload.observation.fields.id.contributing_frames = 0; rejects(r);
	r = sample(SPF_PROC_XYZ); r.payload.observation.period_q16 = UINT64_MAX; rejects(r);
	r = sample(SPF_PROC_XYZ); r.payload.observation.metrics &= ~SPF_PROC_CFO; rejects(r);
	r = sample(SPF_PROC_XYZ); r.payload.observation.missed_slots = 65536; rejects(r);
	r = sample(SPF_PROC_XYZ); r.payload.observation.slip_samples = -40000; rejects(r);
	r = sample(SPF_PROC_XYZ); r.payload.observation.lock_flags = SPF_PROC_NEW_LOCK; rejects(r);
	r = sample(SPF_PROC_EDGE); r.payload.observation.fields.edge.phase_q16 = UINT64_C(80000) << 16; rejects(r);
	r = terminal(); r.payload.terminal.restored = false; rejects(r);
}
static void streams(void)
{
	struct spf_processed_verifier s = {0};
	struct spf_processed_record c = caps(), v = visit(), t = terminal(), r;
	assert(spf_processed_consume(&s,&v) == -EPROTO);
	assert(!spf_processed_consume(&s,&c));
	assert(!spf_processed_consume(&s,&v));
	assert(spf_processed_consume(&s,&v) == -EPROTO);
	r = sample(SPF_PROC_CODE5); assert(spf_processed_consume(&s,&r) == -EPROTO);
	r = sample(SPF_PROC_XYZ); r.generation++; assert(spf_processed_consume(&s,&r) == -EPROTO);
	r = sample(SPF_PROC_XYZ); r.payload.observation.end = v.payload.summary.covered_end+1;
	assert(spf_processed_consume(&s,&r) == -EPROTO);
	for (unsigned kind = SPF_PROC_XYZ; kind <= SPF_PROC_EDGE; kind++) {
		r = sample(kind);
		if (kind == SPF_PROC_D24) {
			r.payload.observation.metrics |= SPF_PROC_POWER;
			assert(spf_processed_consume(&s,&r) == -EPROTO);
			r.payload.observation.metrics = 0;
		}
		assert(!spf_processed_consume(&s,&r));
	}
	assert(spf_processed_finish(&s) < 0);
	t.payload.terminal.records++;
	assert(spf_processed_consume(&s,&t) == -EPROTO);
	t = terminal();
	assert(!spf_processed_consume(&s,&t));
	assert(!spf_processed_finish(&s));
	assert(spf_processed_consume(&s,&v) == -EPROTO);

	/* Table full before STOP; next tune failed and produced zero rows. */
	s = (struct spf_processed_verifier){0};
	v.payload.summary.flags |= SPF_PROC_FULL | SPF_PROC_UNKNOWN_LOSS;
	v.payload.summary.covered_end--; v.payload.summary.dropped = 3; v.payload.summary.records = 0;
	assert(!spf_processed_consume(&s,&c));
	assert(!spf_processed_consume(&s,&v));
	v.payload.summary = (struct spf_processed_visit){.channel = 2, .reader_mask = 1,
		.requested_if_hz = 1341810376, .dwell_samples = 1200000, .error = -ETIMEDOUT};
	v.visit = 1;
	assert(!spf_processed_consume(&s,&v));
	t.payload.terminal.records = 0; t.payload.terminal.dropped = 3; t.payload.terminal.visits = 2;
	assert(spf_processed_consume(&s,&t) == -EPROTO);
	t.payload.terminal.full_visits = 1; t.payload.terminal.error = -ETIMEDOUT;
	assert(!spf_processed_consume(&s,&t));
	assert(!spf_processed_finish(&s));
}
int main(void)
{
	roundtrip(caps()); roundtrip(visit()); roundtrip(terminal());
	for (unsigned kind = SPF_PROC_XYZ; kind <= SPF_PROC_EDGE; kind++) roundtrip(sample(kind));
	invalid_records();
	streams();
	puts("PASS: processed scan v1 records, masks, epochs, coverage and terminal accounting");
	return 0;
}
