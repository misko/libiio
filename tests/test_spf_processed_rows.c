/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "spf-processed-rows.h"

static void test_edge_scores(void)
{
	const uint32_t base = SPF_PROC_CFO | SPF_PROC_LOCK | SPF_PROC_QUALITY;
	const uint32_t measured = base | SPF_PROC_PERIOD | SPF_PROC_MISSES | SPF_PROC_SLIP;
	static struct spf_processed_batch batch;
	uint32_t w[32] = {0};
	w[0] = 1000;
	w[8] = UINT32_MAX;
	w[24] = 42240;
	w[17] = SPF_PROC_LOCKED | SPF_PROC_NEW_LOCK;

	for (unsigned branch = 0; branch < 3; branch++) {
		bool folded = branch == 0;
		bool lower = branch != 2;
		w[16] = folded ? base : measured;
		w[19] = folded ? 0 : 80000U << 16;
		w[20] = folded ? 0 : 1;
		for (unsigned peak = 0; peak <= 512; peak++) {
			for (unsigned background = 0; background <= 512; background++) {
				w[18] = w[27] = peak;
				w[28] = background;
				batch.count = 0;
				int rc = spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, lower, w, 50000);
				if (background > peak || peak > (folded ? 511U : 256U)) {
					assert(rc == -EPROTO && batch.count == 0);
				} else {
					uint32_t expected = (peak - background) * 1000000U / (folded ? 512U : 256U);
					assert(rc == 0 && batch.count == 1);
					assert(batch.rows[0].payload.observation.fields.edge.margin_ppm == expected);
				}
			}
		}
	}

	/* Retained upper edge and malformed signatures must never gain a 9th bit. */
	w[16] = base;
	w[18] = w[27] = 430;
	w[28] = 92;
	w[19] = w[20] = 0;
	batch.count = 0;
	assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, false, w, 50000) == -EPROTO);
	for (unsigned bit = 0; bit < 32; bit++) {
		w[16] = base ^ (UINT32_C(1) << bit);
		assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == -EPROTO);
	}
	w[16] = base;
	for (unsigned flags = 0; flags < 8; flags++) {
		w[17] = flags;
		if (flags != (SPF_PROC_LOCKED | SPF_PROC_NEW_LOCK))
			assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == -EPROTO);
	}
	w[17] = SPF_PROC_LOCKED | SPF_PROC_NEW_LOCK;
	for (unsigned index = 18; index <= 22; index++) {
		w[index]++;
		assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == -EPROTO);
		w[index]--;
	}
	assert(batch.count == 0);
	assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == 0);
	assert(batch.rows[0].payload.observation.fields.edge.margin_ppm == 660156);
	w[27] = w[18] = UINT32_MAX;
	assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == -EPROTO);
	w[8] = 1000001;
	assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == -EPROTO);
	w[8] = 1000000;
	assert(spf_processed_detector_row(true, &batch, SPF_PROC_EDGE, true, w, 50000) == 0);
	assert(batch.rows[1].payload.observation.fields.edge.margin_ppm == 1000000);
}

int main(void)
{
	static struct spf_processed_batch b;
	uint32_t w[32]={0};
	b.arm=100; w[0]=200; w[2]=(uint32_t)-1500;
	w[3]=(3U<<30)|(17U<<16);
	w[4]=0x1234; w[6]=0xff;
	assert(!spf_processed_detector_row(false,&b,SPF_PROC_XYZ,false,w,1000));
	struct spf_processed_observation *o=&b.rows[0].payload.observation;
	assert(b.count==1 && o->end==992 && o->event==200 && o->lock_flags==3 && o->quality==17);
	assert(o->fields.xyz.value[0]==0x1234 && o->fields.xyz.mask[0]==255 && o->cfo_hz==-1500);
	assert(!spf_processed_detector_row(false,&b,SPF_PROC_XYZ,false,w,991));
	assert(b.count==1 && b.dropped==1 && b.flags==SPF_PROC_PARTIAL);

	w[16]=SPF_PROC_CFO; w[23]=(uint32_t)-40; w[24]=700;
	w[4]=0x7fff0000; w[5]=0xffff9000;
	w[6]=(1U<<16)|1; w[7]=(3U<<16)|11;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_CODE5,false,w,900));
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_D24,false,w,900));
	o=&b.rows[1].payload.observation;
	assert(o->fields.id.value==0 && o->fields.id.mask==0x7fff && o->fields.id.checks==1);
	o=&b.rows[2].payload.observation;
	assert(o->fields.id.value==0x9000 && o->fields.id.contributing_frames==11 && o->fields.id.checks==3);
	assert(o->first==160 && o->end==900 && !o->quality);
	w[7]=0;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_D24,false,w,900) && b.count==3);
	w[4]=0; w[5]=1; w[6]=1; w[7]=2;
	w[8]=UINT32_MAX; w[27]=237; w[28]=182;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_EDGE,false,w,900));
	o=&b.rows[3].payload.observation;
	assert(o->fields.edge.phase_q16==(UINT64_C(1)<<32));
	assert(o->fields.edge.margin_ppm==(55U*1000000U>>8));
	w[27]=177;
	assert(spf_processed_detector_row(true,&b,SPF_PROC_EDGE,false,w,900)==-EPROTO);
	w[8]=275000;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_EDGE,false,w,900));
	assert(b.rows[4].payload.observation.fields.edge.margin_ppm==275000);
	w[23]=(uint32_t)-201;
	assert(spf_processed_detector_row(true,&b,SPF_PROC_EDGE,false,w,900)==-ERANGE);
	test_edge_scores();
	puts("BIT1/SCN1 row interpretation: PASS");
	return 0;
}
