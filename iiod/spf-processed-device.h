/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_DEVICE_H
#define SPF_PROCESSED_DEVICE_H
#include "spf-processed-scan.h"
struct iio_context;
/* Probe or run on the board's local IIO context. Neither entry opens an RX DMA buffer. */
int spf_processed_device_request(const struct iio_context *, const uint8_t *, size_t,
				 bool check_only, uint8_t **result, size_t *size);
int spf_processed_device_lock(const struct iio_context *);
int spf_processed_device_geometry(const struct iio_context *, uint8_t *wire);
int spf_processed_device_caps(const struct iio_context *, uint8_t *wire);
#endif
