/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_ROWS_H
#define SPF_PROCESSED_ROWS_H
#include "spf-processed-scan.h"
int spf_processed_detector_row(bool extended, struct spf_processed_batch *batch,
			      enum spf_processed_kind kind, bool lower_edge, const uint32_t *words, uint64_t upper);
#endif
