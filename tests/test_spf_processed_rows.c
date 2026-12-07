/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "spf-processed-rows.h"

int main(void)
{
	static struct spf_processed_batch b;
	uint32_t w[32]={0};
	b.arm=100; w[0]=200; w[2]=(uint32_t)-1500;
	w[3]=(3U<<30)|(17U<<16);
	w[4]=0x1234; w[6]=0xff;
	assert(!spf_processed_detector_row(false,&b,SPF_PROC_XYZ,w,1000));
	struct spf_processed_observation *o=&b.rows[0].payload.observation;
	assert(b.count==1 && o->end==992 && o->event==200 && o->lock_flags==3 && o->quality==17);
	assert(o->fields.xyz.value[0]==0x1234 && o->fields.xyz.mask[0]==255 && o->cfo_hz==-1500);
	assert(!spf_processed_detector_row(false,&b,SPF_PROC_XYZ,w,991));
	assert(b.count==1 && b.dropped==1 && b.flags==SPF_PROC_PARTIAL);

	w[16]=SPF_PROC_CFO; w[23]=(uint32_t)-40; w[24]=700;
	w[4]=0x7fff0000; w[5]=0xffff9000;
	w[6]=(1U<<16)|1; w[7]=(3U<<16)|11;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_CODE5,w,900));
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_D24,w,900));
	o=&b.rows[1].payload.observation;
	assert(o->fields.id.value==0 && o->fields.id.mask==0x7fff && o->fields.id.checks==1);
	o=&b.rows[2].payload.observation;
	assert(o->fields.id.value==0x9000 && o->fields.id.contributing_frames==11 && o->fields.id.checks==3);
	assert(o->first==160 && o->end==900 && !o->quality);
	w[7]=0;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_D24,w,900) && b.count==3);
	w[4]=0; w[5]=1; w[6]=1; w[7]=2;
	w[8]=UINT32_MAX; w[27]=237; w[28]=182;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_EDGE,w,900));
	o=&b.rows[3].payload.observation;
	assert(o->fields.edge.phase_q16==(UINT64_C(1)<<32));
	assert(o->fields.edge.margin_ppm==(55U*1000000U>>8));
	w[27]=177;
	assert(spf_processed_detector_row(true,&b,SPF_PROC_EDGE,w,900)==-EPROTO);
	w[8]=275000;
	assert(!spf_processed_detector_row(true,&b,SPF_PROC_EDGE,w,900));
	assert(b.rows[4].payload.observation.fields.edge.margin_ppm==275000);
	w[23]=(uint32_t)-201;
	assert(spf_processed_detector_row(true,&b,SPF_PROC_EDGE,w,900)==-ERANGE);
	puts("BIT1/SCN1 row interpretation: PASS");
	return 0;
}
