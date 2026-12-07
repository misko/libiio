/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Run the actual private MMIO finish path against an anonymous shared register
 * page. The child models only the FPGA's autonomous status transition. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../iiod/spf-processed-device.c"
#include <assert.h>
#include <sys/wait.h>

static void exercise(bool extended, bool completes, int original, int expected)
{
	volatile uint32_t *regs = mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
	assert(regs != MAP_FAILED);
	struct device d={.io=regs,.active=true,.extended=extended};
	regs[1]=1; regs[2]=1;
	pid_t child=fork(); assert(child>=0);
	if (!child) {
		if (completes) {
			pause_us(1300);
			if (regs[1]!=1) _exit(1);
			regs[2]=2;
		} else {
			while (regs[1]) pause_us(30);
			regs[2]=2;
		}
		_exit(0);
	}
	uint64_t before=now_ns();
	assert(finish_window(&d,original)==expected);
	uint64_t elapsed=now_ns()-before;
	if (extended && !completes && !original) assert(elapsed>=SCN1_DRAIN_TIMEOUT_NS);
	int status;
	assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
	assert(!d.active && regs[1]==0 && regs[2]==2);
	munmap((void *)regs,4096);
}
int main(void)
{
	alarm(5);
	exercise(true,true,0,0);
	exercise(true,false,0,-ETIMEDOUT);
	exercise(true,false,-ESTALE,-ESTALE);
	exercise(false,false,0,0);
	puts("SCN1 autonomous drain, abort and legacy BIT1 STOP: PASS");
	return 0;
}
