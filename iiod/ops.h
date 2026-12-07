/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * libiio - Library for interfacing industrial I/O (IIO) devices
 *
 * Copyright (C) 2014 Analog Devices, Inc.
 * Author: Paul Cercueil <paul.cercueil@analog.com>
 */

#ifndef __OPS_H__
#define __OPS_H__

#include "../iio-config.h"
#include "queue.h"
#include "spf-processed-lease.h"

#include <endian.h>
#include <errno.h>
#include <iio.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#if WITH_AIO
#include <libaio.h>
#endif

#define IIOD_PORT 30431

#ifndef __bswap_constant_16
#define __bswap_constant_16(x) \
	((unsigned short int) ((((x) >> 8) & 0xff) | (((x) & 0xff) << 8)))
#endif

#ifndef __bswap_constant_32
#define __bswap_constant_32(x) \
	((((x) & 0xff000000) >> 24) | (((x) & 0x00ff0000) >>  8) | \
	 (((x) & 0x0000ff00) <<  8) | (((x) & 0x000000ff) << 24))
#endif

#define BIT(x) (1 << (x))
#define BIT_MASK(bit) BIT((bit) % 32)
#define BIT_WORD(bit) ((bit) / 32)
#define TEST_BIT(addr, bit) (!!(*(((uint32_t *) addr) + BIT_WORD(bit)) \
		& BIT_MASK(bit)))

struct thread_pool;
extern struct thread_pool *main_thread_pool;

enum iio_attr_type {
	IIO_ATTR_TYPE_DEVICE,
	IIO_ATTR_TYPE_DEBUG,
	IIO_ATTR_TYPE_BUFFER,
};

struct parser_pdata {
	struct iio_context *ctx;
	bool stop, verbose;
	int fd_in, fd_out;

	SLIST_HEAD(ParserDataThdHead, ThdEntry) thdlist_head;

	/* Used as temporaries placements by the lexer */
	struct iio_device *dev;
	struct iio_channel *chn;
	bool channel_is_output;
	bool fd_in_is_socket, fd_out_is_socket;
	bool is_usb;
#if WITH_AIO
	io_context_t aio_ctx;
	int aio_eventfd;
	pthread_mutex_t aio_mutex;
#endif
	struct thread_pool *pool;

	const void *xml_zstd;
	size_t xml_zstd_len;

	ssize_t (*writefd)(struct parser_pdata *pdata, const void *buf, size_t len);
	ssize_t (*readfd)(struct parser_pdata *pdata, void *buf, size_t len);
};

extern bool server_demux; /* Defined in iiod.c */

void iiod_set_rw_cpu_affinity(int cpu);

static inline void *zalloc(size_t size)
{
	return calloc(1, size);
}

void interpreter(struct iio_context *ctx, int fd_in, int fd_out, bool verbose,
		 bool is_socket, bool is_usb, bool use_aio, struct thread_pool *pool,
		 const void *xml_zstd, size_t xml_zstd_len);

int init_usb_daemon(const char *ffs, unsigned int nb_pipes);
int start_usb_daemon(struct iio_context *ctx, const char *ffs,
		bool debug, bool use_aio, unsigned int nb_pipes,
		int ep0_fd, struct thread_pool *pool,
		const void *xml_zstd, size_t xml_zstd_len);
int start_serial_daemon(struct iio_context *ctx, const char *uart_params,
			bool debug, struct thread_pool *pool,
			const void *xml_zstd, size_t xml_zstd_len);

int open_dev(struct parser_pdata *pdata, struct iio_device *dev,
		size_t samples_count, const char *mask, bool cyclic);
int open_dev_with_metadata(struct parser_pdata *pdata,
		struct iio_device *dev, size_t samples_count, const char *mask,
		size_t request_bytes);
int close_dev(struct parser_pdata *pdata, struct iio_device *dev);

ssize_t rw_dev(struct parser_pdata *pdata, struct iio_device *dev,
		unsigned int nb, bool is_write);
ssize_t rw_dev_with_metadata(struct parser_pdata *pdata,
		struct iio_device *dev, size_t nb,
		size_t metadata_capacity);
ssize_t rw_dev_with_metadata_async(struct parser_pdata *pdata,
		struct iio_device *dev, size_t nb,
		size_t metadata_capacity, size_t frames,
		enum iio_buffer_metadata_overrun_policy overrun_policy);
ssize_t read_buffer_metadata_status(struct parser_pdata *pdata,
		struct iio_device *dev, size_t status_capacity);
ssize_t read_adaptive_scan(struct parser_pdata *pdata,
		struct iio_device *dev);
ssize_t processed_scan_geometry(struct parser_pdata *);
int processed_scan_reservation(struct parser_pdata *, enum spf_processed_lease_command,
			       const char *session, const char *generation, const char *secret);
ssize_t processed_scan_command(struct parser_pdata *pdata, bool check_only, const char *length);
ssize_t read_adaptive_scan_capabilities(struct parser_pdata *pdata,
					 size_t capacity, uint16_t version);
ssize_t read_adaptive_scan_time(struct parser_pdata *, struct iio_device *, size_t);
ssize_t read_adaptive_scan_diagnostics(struct parser_pdata *, struct iio_device *, size_t);
ssize_t read_adaptive_scan_control(struct parser_pdata *, struct iio_device *, size_t, bool, unsigned);
void read_adaptive_scan_time_capabilities(struct parser_pdata *);
ssize_t submit_adaptive_scan_feedback(struct parser_pdata *pdata,
		struct iio_device *dev, size_t bytes);
ssize_t read_adaptive_scan_ack(struct parser_pdata *pdata,
		struct iio_device *dev, size_t capacity);
ssize_t drain_buffer_metadata(struct parser_pdata *pdata,
		struct iio_device *dev, size_t metadata_capacity);
int submit_metadata_feedback(struct parser_pdata *pdata, struct iio_device *dev,
	const char *hex);
int cancel_buffer_metadata(struct parser_pdata *pdata,
		struct iio_device *dev);

ssize_t read_dev_attr(struct parser_pdata *pdata, struct iio_device *dev,
		const char *attr, enum iio_attr_type type);
ssize_t write_dev_attr(struct parser_pdata *pdata, struct iio_device *dev,
		const char *attr, size_t len, enum iio_attr_type type);

ssize_t read_chn_attr(struct parser_pdata *pdata, struct iio_channel *chn,
		const char *attr);
ssize_t write_chn_attr(struct parser_pdata *pdata, struct iio_channel *chn,
		const char *attr, size_t len);

ssize_t get_trigger(struct parser_pdata *pdata, struct iio_device *dev);
ssize_t set_trigger(struct parser_pdata *pdata,
		struct iio_device *dev, const char *trig);

int set_timeout(struct parser_pdata *pdata, unsigned int timeout);
int set_buffers_count(struct parser_pdata *pdata,
		struct iio_device *dev, long value);

ssize_t read_line(struct parser_pdata *pdata, char *buf, size_t len);
ssize_t write_all(struct parser_pdata *pdata, const void *src, size_t len);

static __inline__ void output(struct parser_pdata *pdata, const char *text)
{
	if (write_all(pdata, text, strlen(text)) <= 0)
		pdata->stop = true;
}

static __inline__ int poll_nointr(struct pollfd *pfd, unsigned int num_pfd)
{
	int ret;

	do {
		ret = poll(pfd, num_pfd, -1);
	} while (ret == -1 && errno == EINTR);

	return ret;
}

#endif /* __OPS_H__ */
