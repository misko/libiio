/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spf-processed-scan.h"
#include "spf-processed-wire.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

int spf_processed_geometry(void *wire, uint32_t recorder, uint32_t format, bool engineering,
			   uint32_t readers, uint32_t channels)
{
	uint8_t *p=wire;
	if (!p || (readers & ~15U) || !channels || channels>255) return -EINVAL;
	memcpy(p,"P60G",4); put16(p+4,1); put16(p+6,SPF_PROC_GEOMETRY_BYTES);
	put32(p+8,recorder); put32(p+12,format); put32(p+16,engineering);
	for (unsigned i=0;i<SPF_PROC_READERS;i++) put32(p+20+i*4,(readers & (1U<<i)) ? channels : 0);
	put32(p+36,crc32(p,36));
	return 0;
}

int spf_processed_discover(void *wire, size_t n, uint32_t readers)
{
	uint8_t *p = wire;
	if (!p || n < SPF_PROC_DISCOVERY_BYTES || (readers & ~15U)) return -EINVAL;
	memcpy(p, "P60C", 4); put16(p+4,1); put16(p+6,32);
	put32(p+8,SPF_PROC_RATE); put32(p+12,readers); put32(p+16,SPF_PROC_TARGETS);
	put32(p+20,SPF_PROC_MAX_VISITS); put32(p+24,SPF_PROC_SPOOL_BYTES); put32(p+28,crc32(p,28));
	return 0;
}

int spf_processed_plan_decode(struct spf_processed_plan *plan, const void *wire, size_t n)
{
	const uint8_t *p = wire;
	struct spf_processed_plan parsed = {0};
	if (!plan || !p || n < SPF_PROC_PLAN_HEADER_BYTES + 4 || n > SPF_PROC_MAX_REQUEST)
		return -EMSGSIZE;
	if (memcmp(p,"P60Q",4) || get16(p+4)!=1 || get16(p+6)!=SPF_PROC_PLAN_HEADER_BYTES)
		return -EPROTONOSUPPORT;
	parsed.count = get32(p+24);
	if (!parsed.count || parsed.count > SPF_PROC_TARGETS ||
	    n != SPF_PROC_PLAN_HEADER_BYTES + parsed.count*SPF_PROC_TARGET_BYTES + 4)
		return -EMSGSIZE;
	if (get32(p+n-4) != crc32(p,n-4)) return -EBADMSG;
	parsed.session = get64(p+8); parsed.generation = get64(p+16);
	parsed.sweeps = get32(p+28); parsed.spool_bytes = get32(p+32); parsed.guard = get32(p+36);
	memcpy(parsed.digest,p+40,32);
	if (!parsed.session || !parsed.generation || !nonzero(parsed.digest,32) ||
	    !parsed.sweeps || parsed.sweeps > SPF_PROC_MAX_VISITS / parsed.count ||
	    parsed.spool_bytes > SPF_PROC_SPOOL_BYTES || parsed.guard != SPF_PROC_MIN_WINDOW)
		return -EINVAL;
	if (parsed.spool_bytes < SPF_PROC_CAP_BYTES + SPF_PROC_VISIT_BYTES + SPF_PROC_TERMINAL_BYTES)
		return -ENOSPC;
	for (unsigned i=0; i<parsed.count; i++) {
		const uint8_t *row = p+SPF_PROC_PLAN_HEADER_BYTES+i*SPF_PROC_TARGET_BYTES;
		struct spf_processed_target *t = &parsed.targets[i];
		t->channel = get32(row); t->readers = get32(row+4); t->dwell_samples = get32(row+8);
		t->side = get32(row+12); t->profile.frequency_hz = get64(row+16);
		t->profile.crc32 = get32(row+24); memcpy(t->profile.values,row+28,16);
		t->profile.profile = i % SPF_SCAN_RADIO_MAX_PROFILES;
		if (!t->channel || t->channel > 8 || !t->readers || (t->readers & ~15U) ||
		    t->dwell_samples < SPF_PROC_MIN_WINDOW || t->dwell_samples > SPF_PROC_MAX_WINDOW ||
		    t->dwell_samples % 60000 || t->profile.frequency_hz < UINT64_C(70000000) ||
		    t->profile.frequency_hz > UINT64_C(6000000000) || t->side > 2 ||
		    (!!(t->readers & SPF_PROC_READER(SPF_PROC_EDGE)) != !!t->side) ||
		    !t->profile.crc32 || crc32(t->profile.values,16) != t->profile.crc32)
			return -EINVAL;
	}
	*plan = parsed;
	return 0;
}

struct spool {
	uint8_t *data;
	size_t used, capacity;
	struct spf_processed_verifier verify;
};
static int append(struct spool *s, const struct spf_processed_record *r)
{
	size_t bytes = spf_processed_size(r->kind);
	if (!bytes || bytes > s->capacity-s->used) return -ENOSPC;
	int rc = spf_processed_encode(r,s->data+s->used,s->capacity-s->used);
	if (!rc) rc = spf_processed_consume(&s->verify,r);
	if (!rc) s->used += bytes;
	return rc;
}
static int visit(struct spf_processed_backend *b, const struct spf_processed_plan *plan,
		 struct spool *s, uint64_t ordinal, struct spf_processed_batch *batch)
{
	unsigned target = ordinal % plan->count;
	const struct spf_processed_target *t = &plan->targets[target];
	struct spf_processed_record r = {.kind=SPF_PROC_VISIT,.session=plan->session,
		.generation=plan->generation,.visit=ordinal};
	struct spf_processed_visit *v = &r.payload.summary;
	struct spf_scan_radio_receipt receipt = {0};
	memset(batch,0,sizeof(*batch));
	int error, rc;
	*v = (struct spf_processed_visit){.target_index=target,.channel=t->channel,
		.reader_mask=t->readers,.requested_if_hz=t->profile.frequency_hz,
		.guard_samples=plan->guard,.dwell_samples=t->dwell_samples};
	/* Always leave room for the terminal summary, including on network stalls. */
	if (s->capacity-s->used < SPF_PROC_VISIT_BYTES + SPF_PROC_TERMINAL_BYTES) return -ENOSPC;
	error = b->recall(b->context,target,&receipt);
	if (!error) {
		v->flags = SPF_PROC_TUNED; v->actual_if_hz = receipt.frequency_hz;
		v->load_before = receipt.counter_before; v->load_after = receipt.load_after;
		v->recall_before = receipt.recall_before; v->recall_after = receipt.counter_after;
		error = v->recall_after > UINT64_MAX-plan->guard ? -EOVERFLOW :
			b->capture(b->context,t,v->recall_after+plan->guard,batch);
	}
	if (!error || (batch->flags & SPF_PROC_ARMED)) {
		if (batch->count > SPF_PROC_MAX_ROWS) return -EPROTO;
		v->flags |= batch->flags; v->arm = batch->arm; v->covered_end = batch->covered_end;
		v->stop = batch->stop; v->dropped = batch->dropped;
		size_t available = s->capacity-s->used-SPF_PROC_VISIT_BYTES-SPF_PROC_TERMINAL_BYTES;
		for (unsigned i=0; i<batch->count; i++) {
			size_t bytes = spf_processed_size(batch->rows[i].kind);
			if (!bytes || batch->rows[i].kind < SPF_PROC_XYZ || batch->rows[i].kind > SPF_PROC_EDGE)
				return -EPROTO;
			if (bytes > available) {
				uint32_t omitted = batch->count-i;
				if (UINT32_MAX-v->dropped < omitted) return -EOVERFLOW;
				v->dropped += omitted; v->flags |= SPF_PROC_PARTIAL; error = -ENOSPC;
				break;
			}
			available -= bytes;
			v->records++;
		}
	}
	/* Commit a visit atomically. If a producer returns an invalid record,
	 * retain the acquisition/restore evidence and mark all rows omitted. */
	size_t checkpoint = s->used;
	struct spf_processed_verifier previous = s->verify;
	v->error = error;
	rc = append(s,&r);
	if (rc) return rc;
	for (unsigned i=0; i<v->records; i++) {
		struct spf_processed_record *row = &batch->rows[i];
		row->session = plan->session; row->generation = plan->generation; row->visit = ordinal;
		row->payload.observation.index = i;
		rc = append(s,row);
		if (rc) {
			s->used = checkpoint; s->verify = previous;
			if (UINT32_MAX-v->dropped < v->records) return -EOVERFLOW;
			v->dropped += v->records; v->records = 0;
			v->flags |= SPF_PROC_PARTIAL;
			v->error = -EPROTO;
			rc = append(s,&r);
			return rc ? rc : v->error;
		}
	}
	return error;
}

int spf_processed_check(struct spf_processed_backend *b, const struct spf_processed_plan *plan)
{
	if (!b || !plan || !b->admit) return -EINVAL;
	for (unsigned i=0; i<plan->count; i++) {
		if (plan->targets[i].readers & ~b->readers) return -EOPNOTSUPP;
		int rc = b->admit(b->context,&plan->targets[i]);
		if (rc) return rc;
	}
	return 0;
}

int spf_processed_run(struct spf_processed_backend *b, const void *request, size_t n,
		      uint8_t **output, size_t *bytes)
{
	struct spf_processed_plan plan;
	struct spf_processed_record r = {0};
	struct spool s = {0};
	if (!b || !b->admit || !b->start || !b->recall || !b->capture || !b->restore || !output || !bytes)
		return -EINVAL;
	*output = NULL; *bytes = 0;
	int rc = spf_processed_plan_decode(&plan,request,n);
	if (rc) return rc;
	rc = spf_processed_check(b,&plan);
	if (rc) return rc;
	for (unsigned i=0; i<plan.count; i++)
		if (!nonzero(plan.targets[i].profile.values,16)) return -EINVAL;
	s.capacity = plan.spool_bytes; s.data = malloc(s.capacity);
	if (!s.data) return -ENOMEM;
	struct spf_processed_batch *batch = malloc(sizeof(*batch));
	if (!batch) { free(s.data); return -ENOMEM; }
	r.session = plan.session; r.generation = plan.generation; r.kind = SPF_PROC_CAPS;
	rc = b->start(b->context,&plan,&r.payload.caps);
	/* start must roll back partial ownership itself on failure. */
	if (rc) { free(batch); free(s.data); return rc; }
	rc = append(&s,&r);
	for (uint64_t i=0; !rc && i<(uint64_t)plan.count*plan.sweeps; i++)
		rc = visit(b,&plan,&s,i,batch);
	free(batch);
	memset(&r.payload,0,sizeof(r.payload)); r.kind = SPF_PROC_TERMINAL;
	struct spf_processed_terminal *end = &r.payload.terminal;
	end->visits = s.verify.visits; end->records = s.verify.records;
	end->dropped = s.verify.dropped; end->full_visits = s.verify.full_visits;
	int restore = b->restore(b->context,end);
	end->error = restore ? restore : rc;
	rc = append(&s,&r);
	if (!rc) rc = spf_processed_finish(&s.verify);
	if (rc) { free(s.data); return rc; }
	*output = s.data; *bytes = s.used;
	return 0;
}
