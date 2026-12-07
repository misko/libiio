/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spf-processed-results.h"

#include <errno.h>
#include <string.h>

#define MAGIC UINT32_C(0x52303650) /* P60R */
#define READERS_MASK UINT32_C(15)
#define METRICS_MASK UINT32_C(255)

static void put16(uint8_t *p, uint16_t x)
{
	p[0] = x; p[1] = x >> 8;
}
static void put32(uint8_t *p, uint32_t x)
{
	put16(p, x); put16(p + 2, x >> 16);
}
static void put64(uint8_t *p, uint64_t x)
{
	put32(p, x); put32(p + 4, x >> 32);
}
static uint16_t get16(const uint8_t *p)
{
	return p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t get32(const uint8_t *p)
{
	return get16(p) | ((uint32_t)get16(p + 2) << 16);
}
static uint64_t get64(const uint8_t *p)
{
	return get32(p) | ((uint64_t)get32(p + 4) << 32);
}
static uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t x = UINT32_MAX;
	while (n--) {
		x ^= *p++;
		for (unsigned i = 0; i < 8; i++)
			x = (x >> 1) ^ (UINT32_C(0xedb88320) & (0U - (x & 1)));
	}
	return ~x;
}
static bool nonzero(const uint8_t *p, size_t n)
{
	while (n--) if (*p++) return true;
	return false;
}
size_t spf_processed_size(enum spf_processed_kind kind)
{
	switch (kind) {
	case SPF_PROC_CAPS: return SPF_PROC_CAP_BYTES;
	case SPF_PROC_VISIT: return SPF_PROC_VISIT_BYTES;
	case SPF_PROC_XYZ: return SPF_PROC_XYZ_BYTES;
	case SPF_PROC_CODE5: case SPF_PROC_D24: return SPF_PROC_ID_BYTES;
	case SPF_PROC_EDGE: return SPF_PROC_EDGE_BYTES;
	case SPF_PROC_TERMINAL: return SPF_PROC_TERMINAL_BYTES;
	default: return 0;
	}
}
static bool caps_valid(const struct spf_processed_caps *c)
{
	if (!nonzero(c->boot_id, 16) || !nonzero(c->plan_sha256, 32) || !c->counter_epoch ||
	    c->rate_hz != SPF_PROC_RATE || c->rx_mask != 1 || (c->readers & ~READERS_MASK))
		return false;
	for (unsigned i = 0; i < SPF_PROC_READERS; i++)
		if ((c->metrics[i] & ~METRICS_MASK) || (!(c->readers & (1U << i)) && c->metrics[i]))
			return false;
	if (c->anchor_flags & ~(SPF_PROC_MONOTONIC | SPF_PROC_UTC))
		return false;
	if (!(c->anchor_flags & SPF_PROC_MONOTONIC) &&
	    (c->anchor_flags || c->anchor_sample || c->monotonic_before_ns || c->monotonic_after_ns))
		return false;
	if (!(c->anchor_flags & SPF_PROC_UTC) && (c->utc_ns || c->utc_uncertainty_ns))
		return false;
	return c->monotonic_before_ns <= c->monotonic_after_ns;
}
static bool frequency_valid(uint64_t hz)
{
	return hz >= UINT64_C(70000000) && hz <= UINT64_C(6000000000);
}
static bool visit_valid(const struct spf_processed_visit *v)
{
	if (v->target_index >= 48 || !v->channel || v->channel > 8 ||
	    !v->reader_mask || (v->reader_mask & ~READERS_MASK) ||
	    !frequency_valid(v->requested_if_hz) || !v->dwell_samples || v->error > 0 ||
	    (v->flags & ~(SPF_PROC_TUNED | SPF_PROC_ARMED | SPF_PROC_FULL |
			  SPF_PROC_PARTIAL | SPF_PROC_UNKNOWN_LOSS)))
		return false;
	if (v->flags & SPF_PROC_TUNED) {
		if (!frequency_valid(v->actual_if_hz) ||
		    (v->actual_if_hz > v->requested_if_hz ? v->actual_if_hz - v->requested_if_hz :
		     v->requested_if_hz - v->actual_if_hz) > 2 ||
		    v->load_before > v->load_after || v->load_after > v->recall_before ||
		    v->recall_before > v->recall_after)
			return false;
	} else if (v->actual_if_hz || v->load_before || v->load_after ||
		   v->recall_before || v->recall_after)
		return false;
	if (!(v->flags & SPF_PROC_ARMED))
		return v->error && !(v->flags & ~SPF_PROC_TUNED) && !v->arm && !v->covered_end &&
			!v->stop && !v->records && !v->dropped;
	return (v->flags & SPF_PROC_TUNED) && v->recall_after <= v->arm &&
		v->arm - v->recall_after >= v->guard_samples &&
		v->arm <= UINT64_MAX - v->dwell_samples &&
		v->arm <= v->covered_end && v->covered_end <= v->stop &&
		(v->covered_end == v->stop || (v->flags & (SPF_PROC_FULL | SPF_PROC_UNKNOWN_LOSS))) &&
		(v->stop - v->arm >= v->dwell_samples || v->error || (v->flags & SPF_PROC_PARTIAL));
}
static bool obs_valid(enum spf_processed_kind kind, const struct spf_processed_observation *o)
{
	uint32_t m = o->metrics;
	if (o->first > o->event || o->event >= o->end || (m & ~METRICS_MASK) ||
	    (!(m & SPF_PROC_CFO) && o->cfo_hz) || (!(m & SPF_PROC_POWER) && o->power_mdbfs) ||
	    (!(m & SPF_PROC_SNR) && o->snr_mdb) || (!(m & SPF_PROC_QUALITY) && o->quality) ||
	    (!(m & SPF_PROC_PERIOD) && o->period_q16) ||
	    (!(m & SPF_PROC_MISSES) && o->missed_slots) || (!(m & SPF_PROC_SLIP) && o->slip_samples) ||
	    (!(m & SPF_PROC_LOCK) && o->lock_flags) || (o->lock_flags & ~(SPF_PROC_LOCKED | SPF_PROC_NEW_LOCK)) ||
	    ((o->lock_flags & SPF_PROC_NEW_LOCK) && !(o->lock_flags & SPF_PROC_LOCKED)))
		return false;
	/* Outside half a nominal slot the slot attribution is ambiguous. */
	if ((m & SPF_PROC_PERIOD) && (o->period_q16 < (UINT64_C(40000) << 16) ||
				     o->period_q16 >= (UINT64_C(120000) << 16)))
		return false;
	if (o->missed_slots > UINT16_MAX || o->slip_samples <= -40000 || o->slip_samples >= 40000)
		return false;
	if (kind == SPF_PROC_CODE5 || kind == SPF_PROC_D24) {
		uint32_t allowed = kind == SPF_PROC_CODE5 ? 0x7fff : 0xffff;
		return !((o->fields.id.value | o->fields.id.mask) & ~allowed) && o->fields.id.contributing_frames &&
			!(o->fields.id.checks & ~(SPF_PROC_MARKER_CONFIRMED | SPF_PROC_REPEAT_CONFIRMED));
	}
	if (kind == SPF_PROC_EDGE)
		return o->fields.edge.phase_q16 < (UINT64_C(80000) << 16);
	return kind == SPF_PROC_XYZ;
}
static bool valid(const struct spf_processed_record *r)
{
	if (!r || !r->session || !r->generation)
		return false;
	switch (r->kind) {
	case SPF_PROC_CAPS: return !r->visit && caps_valid(&r->payload.caps);
	case SPF_PROC_VISIT: return visit_valid(&r->payload.summary);
	case SPF_PROC_TERMINAL:
		return !r->visit && r->payload.terminal.error <= 0 &&
			(r->payload.terminal.restored ?
			 (r->payload.terminal.restore_before >= r->payload.terminal.final_counter &&
			  r->payload.terminal.restore_before <= r->payload.terminal.restore_after) :
			 (r->payload.terminal.error && !r->payload.terminal.restore_before && !r->payload.terminal.restore_after));
	default: return spf_processed_size(r->kind) && obs_valid(r->kind, &r->payload.observation);
	}
}

static void encode_caps(uint8_t *p, const struct spf_processed_caps *c)
{
	memcpy(p + 24, c->boot_id, 16); memcpy(p + 40, c->plan_sha256, 32);
	put64(p + 72, c->counter_epoch); put32(p + 80, c->rate_hz);
	put32(p + 84, c->rx_mask); put32(p + 88, c->readers);
	for (unsigned i = 0; i < SPF_PROC_READERS; i++) put32(p + 92 + 4*i, c->metrics[i]);
	put32(p + 108, c->anchor_flags); put64(p + 112, c->anchor_sample);
	put64(p + 120, c->monotonic_before_ns); put64(p + 128, c->monotonic_after_ns);
	put64(p + 136, c->utc_ns); put64(p + 144, c->utc_uncertainty_ns);
}
static void decode_caps(struct spf_processed_caps *c, const uint8_t *p)
{
	memcpy(c->boot_id, p + 24, 16); memcpy(c->plan_sha256, p + 40, 32);
	c->counter_epoch = get64(p + 72); c->rate_hz = get32(p + 80);
	c->rx_mask = get32(p + 84); c->readers = get32(p + 88);
	for (unsigned i = 0; i < SPF_PROC_READERS; i++) c->metrics[i] = get32(p + 92 + 4*i);
	c->anchor_flags = get32(p + 108); c->anchor_sample = get64(p + 112);
	c->monotonic_before_ns = get64(p + 120); c->monotonic_after_ns = get64(p + 128);
	c->utc_ns = get64(p + 136); c->utc_uncertainty_ns = get64(p + 144);
}
static void encode_visit(uint8_t *p, const struct spf_processed_visit *v)
{
	put32(p + 32, v->target_index); put32(p + 36, v->channel);
	put32(p + 40, v->reader_mask); put32(p + 44, v->flags);
	put64(p + 48, v->requested_if_hz); put64(p + 56, v->actual_if_hz);
	put64(p + 64, v->load_before); put64(p + 72, v->load_after);
	put64(p + 80, v->recall_before); put64(p + 88, v->recall_after);
	put64(p + 96, v->arm); put64(p + 104, v->covered_end); put64(p + 112, v->stop);
	put32(p + 120, v->guard_samples); put32(p + 124, v->dwell_samples);
	put32(p + 128, v->records); put32(p + 132, v->dropped); put32(p + 136, (uint32_t)v->error);
}
static void decode_visit(struct spf_processed_visit *v, const uint8_t *p)
{
	v->target_index = get32(p + 32); v->channel = get32(p + 36);
	v->reader_mask = get32(p + 40); v->flags = get32(p + 44);
	v->requested_if_hz = get64(p + 48); v->actual_if_hz = get64(p + 56);
	v->load_before = get64(p + 64); v->load_after = get64(p + 72);
	v->recall_before = get64(p + 80); v->recall_after = get64(p + 88);
	v->arm = get64(p + 96); v->covered_end = get64(p + 104); v->stop = get64(p + 112);
	v->guard_samples = get32(p + 120); v->dwell_samples = get32(p + 124);
	v->records = get32(p + 128); v->dropped = get32(p + 132); v->error = (int32_t)get32(p + 136);
}
static void encode_observation(uint8_t *p, enum spf_processed_kind kind, const struct spf_processed_observation *o)
{
	put32(p + 32, o->index); put32(p + 36, o->metrics);
	put64(p + 40, o->first); put64(p + 48, o->end); put64(p + 56, o->event);
	put32(p + 64, (uint32_t)o->cfo_hz); put32(p + 68, (uint32_t)o->power_mdbfs);
	put32(p + 72, (uint32_t)o->snr_mdb); put32(p + 76, (uint32_t)o->slip_samples);
	put64(p + 80, o->period_q16); put32(p + 88, o->missed_slots);
	put32(p + 92, o->lock_flags); put32(p + 96, o->quality);
	if (kind == SPF_PROC_XYZ) {
		for (unsigned i = 0; i < 3; i++) {
			put64(p + 104 + 16*i, o->fields.xyz.value[i]);
			put64(p + 112 + 16*i, o->fields.xyz.mask[i]);
		}
	} else if (kind == SPF_PROC_EDGE) {
		put64(p + 104, o->fields.edge.phase_q16); put32(p + 112, o->fields.edge.rank);
		put32(p + 116, o->fields.edge.confirmation); put32(p + 120, o->fields.edge.margin_ppm);
	} else {
		put16(p + 104, o->fields.id.value); put16(p + 106, o->fields.id.mask);
		put16(p + 108, o->fields.id.contributing_frames); put16(p + 110, o->fields.id.checks);
	}
}
static void decode_observation(struct spf_processed_observation *o, enum spf_processed_kind kind, const uint8_t *p)
{
	o->index = get32(p + 32); o->metrics = get32(p + 36);
	o->first = get64(p + 40); o->end = get64(p + 48); o->event = get64(p + 56);
	o->cfo_hz = (int32_t)get32(p + 64); o->power_mdbfs = (int32_t)get32(p + 68);
	o->snr_mdb = (int32_t)get32(p + 72); o->slip_samples = (int32_t)get32(p + 76);
	o->period_q16 = get64(p + 80); o->missed_slots = get32(p + 88);
	o->lock_flags = get32(p + 92); o->quality = get32(p + 96);
	if (kind == SPF_PROC_XYZ) {
		for (unsigned i = 0; i < 3; i++) {
			o->fields.xyz.value[i] = get64(p + 104 + 16*i);
			o->fields.xyz.mask[i] = get64(p + 112 + 16*i);
		}
	} else if (kind == SPF_PROC_EDGE) {
		o->fields.edge.phase_q16 = get64(p + 104); o->fields.edge.rank = get32(p + 112);
		o->fields.edge.confirmation = get32(p + 116); o->fields.edge.margin_ppm = get32(p + 120);
	} else {
		o->fields.id.value = get16(p + 104); o->fields.id.mask = get16(p + 106);
		o->fields.id.contributing_frames = get16(p + 108); o->fields.id.checks = get16(p + 110);
	}
}

int spf_processed_encode(const struct spf_processed_record *r, void *wire, size_t capacity)
{
	uint8_t *p = wire;
	if (!p || !valid(r)) return -EINVAL;
	size_t size = spf_processed_size(r->kind);
	if (capacity < size) return -ENOSPC;
	memset(p, 0, size);
	put32(p, MAGIC); p[4] = 1; p[5] = r->kind; put16(p + 6, size);
	put64(p + 8, r->session); put64(p + 16, r->generation);
	if (r->kind == SPF_PROC_CAPS) {
		encode_caps(p, &r->payload.caps);
	} else if (r->kind == SPF_PROC_TERMINAL) {
		const struct spf_processed_terminal *t = &r->payload.terminal;
		put64(p + 24, t->visits); put64(p + 32, t->records); put64(p + 40, t->dropped);
		put64(p + 48, t->full_visits); put64(p + 56, t->final_counter);
		put64(p + 64, t->restore_before); put64(p + 72, t->restore_after);
		put32(p + 80, (uint32_t)t->error); put32(p + 84, t->restored);
	} else {
		put64(p + 24, r->visit);
		if (r->kind == SPF_PROC_VISIT) encode_visit(p, &r->payload.summary);
		else encode_observation(p, r->kind, &r->payload.observation);
	}
	put32(p + size - 4, crc32(p, size - 4));
	return 0;
}
int spf_processed_decode(struct spf_processed_record *r, const void *wire, size_t bytes)
{
	const uint8_t *p = wire;
	struct spf_processed_record next = {0};
	if (!p || !r) return -EINVAL;
	if (bytes < 8) return -EMSGSIZE;
	if (get32(p) != MAGIC || p[4] != 1 || !spf_processed_size(p[5])) return -EPROTONOSUPPORT;
	if (bytes != spf_processed_size(p[5]) || bytes != get16(p + 6)) return -EMSGSIZE;
	if (crc32(p, bytes - 4) != get32(p + bytes - 4)) return -EBADMSG;
	next.kind = p[5]; next.session = get64(p + 8); next.generation = get64(p + 16);
	if (next.kind == SPF_PROC_CAPS) {
		decode_caps(&next.payload.caps, p);
	} else if (next.kind == SPF_PROC_TERMINAL) {
		struct spf_processed_terminal *t = &next.payload.terminal;
		if (get32(p + 84) > 1) return -EBADMSG;
		t->visits = get64(p + 24); t->records = get64(p + 32); t->dropped = get64(p + 40);
		t->full_visits = get64(p + 48); t->final_counter = get64(p + 56);
		t->restore_before = get64(p + 64); t->restore_after = get64(p + 72);
		t->error = (int32_t)get32(p + 80); t->restored = get32(p + 84);
	} else {
		next.visit = get64(p + 24);
		if (next.kind == SPF_PROC_VISIT) {
			if (get32(p + 140)) return -EBADMSG;
			decode_visit(&next.payload.summary, p);
		} else {
			if (get32(p + 100)) return -EBADMSG;
			decode_observation(&next.payload.observation, next.kind, p);
		}
	}
	if (!valid(&next)) return -EBADMSG;
	*r = next;
	return 0;
}

int spf_processed_consume(struct spf_processed_verifier *s, const struct spf_processed_record *r)
{
	if (!s || !valid(r)) return -EINVAL;
	if (s->ended) return -EPROTO;
	if (r->kind == SPF_PROC_CAPS) {
		if (s->started) return -EPROTO;
		s->session = r->session; s->generation = r->generation; s->readers = r->payload.caps.readers;
		memcpy(s->metrics, r->payload.caps.metrics, sizeof(s->metrics));
		s->started = true;
		return 0;
	}
	if (!s->started || r->session != s->session || r->generation != s->generation)
		return -EPROTO;
	if (r->kind == SPF_PROC_TERMINAL) {
		const struct spf_processed_terminal *t = &r->payload.terminal;
		if (s->seen != s->expected || t->visits != s->visits || t->records != s->records ||
		    t->dropped != s->dropped || t->full_visits != s->full_visits ||
		    t->final_counter < s->last_boundary)
			return -EPROTO;
		s->ended = true;
		return 0;
	}
	if (r->kind == SPF_PROC_VISIT) {
		const struct spf_processed_visit *v = &r->payload.summary;
		if (s->expected != s->seen || (!s->have_visit && r->visit) ||
		    (s->have_visit && (s->visit == UINT64_MAX || r->visit != s->visit + 1)) ||
		    (v->reader_mask & ~s->readers) ||
		    ((v->flags & SPF_PROC_TUNED) && v->load_before < s->last_boundary))
			return -EPROTO;
		if (s->visits == UINT64_MAX || s->records > UINT64_MAX - v->records ||
		    s->dropped > UINT64_MAX - v->dropped)
			return -EOVERFLOW;
		s->visits++;
		s->records += v->records; s->dropped += v->dropped;
		if (v->flags & SPF_PROC_FULL) s->full_visits++;
		s->have_visit = true; s->visit = r->visit; s->visit_readers = v->reader_mask;
		s->expected = v->records; s->seen = 0;
		s->covered_from = v->arm; s->covered_until = v->covered_end;
		/* A late software STOP may bracket additional samples. They are
		 * outside the requested exposure even if the recorder saw them. */
		if (s->covered_until > v->arm + v->dwell_samples)
			s->covered_until = v->arm + v->dwell_samples;
		if (v->flags & SPF_PROC_TUNED)
			s->last_boundary = (v->flags & SPF_PROC_ARMED) ? v->stop : v->recall_after;
		return 0;
	}
	const struct spf_processed_observation *o = &r->payload.observation;
	unsigned reader = r->kind - SPF_PROC_XYZ;
	if (!s->have_visit || r->visit != s->visit || s->seen >= s->expected ||
	    o->index != s->seen || !(s->visit_readers & SPF_PROC_READER(r->kind)) ||
	    (o->metrics & ~s->metrics[reader]) ||
	    o->first < s->covered_from || o->end > s->covered_until)
		return -EPROTO;
	s->seen++;
	return 0;
}
int spf_processed_finish(const struct spf_processed_verifier *s)
{
	return s && s->ended ? 0 : -ENODATA;
}
