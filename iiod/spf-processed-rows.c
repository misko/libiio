/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spf-processed-rows.h"
#include <errno.h>

static int offset_counter(uint64_t event, int32_t delta, uint64_t *counter)
{
	if (delta<0) {
		uint32_t magnitude=(uint32_t)(-(int64_t)delta);
		if (event < magnitude) return -ERANGE;
		*counter=event-magnitude;
	} else {
		if (UINT64_MAX-event < (uint32_t)delta) return -ERANGE;
		*counter=event+(uint32_t)delta;
	}
	return 0;
}
static uint64_t pair(const uint32_t *p) { return p[0] | ((uint64_t)p[1]<<32); }

/* BIT1/SCN1 tables contain committed rows only. Reject inconsistent data.
 * Rows partially outside the declared exposure are counted, never substituted. */
int spf_processed_detector_row(bool extended, struct spf_processed_batch *batch, enum spf_processed_kind kind,
		   bool lower_edge, const uint32_t *w, uint64_t upper)
{
	struct spf_processed_record row={.kind=kind};
	struct spf_processed_observation *o=&row.payload.observation;
	o->event=pair(w);
	if (extended) {
		if (offset_counter(o->event,(int32_t)w[23],&o->first) ||
		    offset_counter(o->event,(int32_t)w[24],&o->end)) return -ERANGE;
		o->metrics=w[16];
		if (o->metrics & SPF_PROC_LOCK) o->lock_flags=w[17];
		if (o->metrics & SPF_PROC_QUALITY) o->quality=w[18];
		if (o->metrics & SPF_PROC_PERIOD) o->period_q16=pair(w+19);
		if (o->metrics & SPF_PROC_MISSES) o->missed_slots=w[21];
		if (o->metrics & SPF_PROC_SLIP) o->slip_samples=(int32_t)w[22];
		if (o->metrics & SPF_PROC_POWER) o->power_mdbfs=(int32_t)w[25];
		if (o->metrics & SPF_PROC_SNR) o->snr_mdb=(int32_t)w[26];
	} else {
		o->first=o->event;
		if (offset_counter(o->event,792,&o->end)) return -ERANGE;
		o->metrics=SPF_PROC_CFO | SPF_PROC_QUALITY | SPF_PROC_LOCK;
		o->quality=(w[3]>>16)&0x3fff; o->lock_flags=(w[3]>>31) | ((w[3]>>29)&2);
	}
	if (o->metrics & SPF_PROC_CFO) o->cfo_hz=(int32_t)w[2];
	if (kind==SPF_PROC_XYZ) {
		for (unsigned axis=0;axis<3;axis++) {
			o->fields.xyz.value[axis]=pair(w+4+axis*4);
			o->fields.xyz.mask[axis]=pair(w+6+axis*4);
		}
	} else if (kind==SPF_PROC_EDGE) {
		o->fields.edge.phase_q16=pair(w+4);
		o->fields.edge.rank=w[6]; o->fields.edge.confirmation=w[7];
		if (w[8]==UINT32_MAX) {
			/* The folded lower-edge acquisition emits an unmeasured new
			 * lock. Its peak and background share a 9-bit scale. Measured
			 * fingerprint correlations use 256 as their unit score. */
			bool folded = extended && lower_edge &&
				o->metrics == (SPF_PROC_CFO | SPF_PROC_LOCK | SPF_PROC_QUALITY) &&
				o->lock_flags == (SPF_PROC_LOCKED | SPF_PROC_NEW_LOCK);
			if (folded && (o->quality != w[27] || w[19] || w[20] || w[21] || w[22]))
				return -EPROTO;
			if (w[27] > (folded ? 511U : 256U) || w[28] > w[27])
				return -EPROTO;
			o->fields.edge.margin_ppm = (w[27] - w[28]) * 1000000U / (folded ? 512U : 256U);
		} else {
			if (w[8]>1000000) return -EPROTO;
			o->fields.edge.margin_ppm=w[8];
		}
	} else {
		unsigned off=kind==SPF_PROC_CODE5 ? 4 : 5;
		o->fields.id.value=(uint16_t)w[off];
		o->fields.id.mask=(uint16_t)(w[off]>>16);
		o->fields.id.contributing_frames=(uint16_t)w[off+2];
		o->fields.id.checks=(uint16_t)(w[off+2]>>16);
		if (!o->fields.id.contributing_frames) return 0;
	}
	if (o->first>o->event || o->event>=o->end) return -EPROTO;
	if (o->first<batch->arm || o->end>upper) {
		if (batch->dropped==UINT32_MAX) return -EOVERFLOW;
		batch->flags |= SPF_PROC_PARTIAL; batch->dropped++;
		return 0;
	}
	if (batch->count>=SPF_PROC_MAX_ROWS) return -EOVERFLOW;
	batch->rows[batch->count++]=row;
	return 0;
}
