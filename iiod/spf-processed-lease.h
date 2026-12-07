/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_LEASE_H
#define SPF_PROCESSED_LEASE_H
#include <stddef.h>
#include <stdint.h>
struct parser_pdata;
enum spf_processed_lease_command { SPF_PROC_CLAIM, SPF_PROC_IDLE, SPF_PROC_RELEASE };
int spf_processed_lease(struct parser_pdata *, enum spf_processed_lease_command,
			const char *session, const char *generation, const char *secret);
int spf_processed_lease_begin(struct parser_pdata *, const uint8_t *request, size_t bytes);
void spf_processed_lease_end(void);
void spf_processed_lease_disconnect(struct parser_pdata *);
#endif
