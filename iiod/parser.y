%{
// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * libiio - Library for interfacing industrial I/O (IIO) devices
 *
 * Copyright (C) 2014 Analog Devices, Inc.
 * Author: Paul Cercueil <paul.cercueil@analog.com>
 */

#include "ops.h"
#include "parser.h"
#include "spf-scan-protocol.h"

#include <errno.h>
#include <string.h>

void yyerror(yyscan_t scanner, const char *msg);
%}

%code requires {
#ifndef YY_TYPEDEF_YY_SCANNER_T
#define YY_TYPEDEF_YY_SCANNER_T
typedef void *yyscan_t;
#endif

#include "../iio-config.h"
#include "../debug.h"

#include <stdbool.h>
#include <sys/socket.h>

int yylex();
int yylex_init_extra(void *d, yyscan_t *scanner);
int yylex_destroy(yyscan_t yyscanner);

void * yyget_extra(yyscan_t scanner);
ssize_t yy_input(yyscan_t scanner, char *buf, size_t max_size);

#define ECHO do { \
		struct parser_pdata *pdata = yyget_extra(yyscanner); \
		write_all(pdata, yytext, yyleng); \
	} while (0)

#define YY_INPUT(buf,result,max_size) do { \
		ssize_t res = yy_input(yyscanner, buf, max_size); \
		result = res <= 0 ? YY_NULL : (size_t) res; \
	} while (0)
}

%define api.pure
%lex-param { yyscan_t scanner }
%parse-param { yyscan_t scanner }

%union {
	char *word;
	struct iio_device *dev;
	struct iio_channel *chn;
	long value;
}

%token SPACE
%token END

%token VERSION
%token EXIT
%token HELP
%token OPEN
%token OPENM
%token CLOSE
%token PRINT
%token ZPRINT
%token READ
%token READBUF
%token READBUFM
%token READBUFMA
%token READBUFMSTAT
%token READSCAN
%token PROC60GEOM PROC60CAPS PROC60CHECK PROC60RUN PROC60CLAIM PROC60IDLE PROC60RELEASE
%token SCANCAPS
%token SCANCAPS2
%token SCANCAPS3
%token SCANCAPS4
%token SCANCAPS5
%token SCANCAPS7
%token SCANSTATUS7
%token SCANSTOP7
%token SCANCAPS8
%token SCANCAPS8RX1
%token SCANSTATUS8
%token SCANSTOP8
%token SCANCAPS6
%token SCANSTATUS6
%token SCANSTOP6
%token SCANCAPS5M
%token SCANSTATUS
%token SCANSTOP
%token SCANFEEDBACK
%token SCANACK
%token SCANTIME
%token SCANDIAG
%token SCANTIMECAPS
%token CANCELBUFM
%token DRAINBUFM
%token FEEDBACKBUFM
%token WRITEBUF
%token WRITE
%token SETTRIG
%token GETTRIG
%token TIMEOUT
%token DEBUG_ATTR
%token BUFFER_ATTR
%token IN_OUT
%token CYCLIC
%token SET
%token BUFFERS_COUNT

%token <word> WORD
%token <dev> DEVICE
%token <chn> CHANNEL
%token <value> VALUE;

%destructor { IIO_DEBUG("Freeing token \"%s\"\n", $$); free($$); } <word>

%start Line
%%

Line:
	END {
		YYACCEPT;
	}
	| EXIT END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		pdata->stop = true;
		YYACCEPT;
	}
	| HELP END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		output(pdata, "Available commands:\n\n"
		"\tHELP\n"
		"\t\tPrint this help message\n"
		"\tEXIT\n"
		"\t\tClose the current session\n"
		"\tPRINT\n"
		"\t\tDisplays a XML string corresponding to the current IIO context\n"
		"\tZPRINT\n"
		"\t\tGet a compressed XML string corresponding to the current IIO context\n"
		"\tVERSION\n"
		"\t\tGet the version of libiio in use\n"
		"\tTIMEOUT <timeout_ms>\n"
		"\t\tSet the timeout (in ms) for I/O operations\n"
		"\tOPEN <device> <samples_count> <mask> [CYCLIC]\n"
		"\t\tOpen the specified device with the given mask of channels\n"
		"\tOPENM <device> <samples_count> <mask> <request_bytes>\n"
		"\t\tOpen an RX buffer for capture-associated metadata\n"
		"\tCLOSE <device>\n"
		"\t\tClose the specified device\n"
		"\tREAD <device> DEBUG|BUFFER|[INPUT|OUTPUT <channel>] [<attribute>]\n"
		"\t\tRead the value of an attribute\n"
		"\tWRITE <device> DEBUG|BUFFER|[INPUT|OUTPUT <channel>] [<attribute>] <bytes_count>\n"
		"\t\tSet the value of an attribute\n"
		"\tREADBUF <device> <bytes_count>\n"
		"\t\tRead raw data from the specified device\n"
		"\tREADBUFM <device> <bytes_count> <metadata_capacity>\n"
		"\tREADSCAN <device>\n"
		"\t\tStream feature-103 visit records and complete IQ visits\n"
		"\tPROC60CAPS\n"
		"\tPROC60GEOM\n"
		"\tPROC60CHECK <plan-bytes>\n"
		"\tPROC60RUN <plan-bytes>\n"
		"\tPROC60CLAIM|PROC60IDLE|PROC60RELEASE <session> <generation> <secret>\n"
		"\tSCANCAPS <capacity>\n"
		"\tSCANCAPS2 <capacity>\n"
		"\tSCANCAPS3 <capacity>\n"
		"\tSCANCAPS4 <capacity>\n"
		"\tSCANTIMECAPS\n"
		"\tSCANTIME <device> <query_bytes>\n"
		"\tSCANFEEDBACK <device> <bytes>\n"
		"\tSCANACK <device> <capacity>\n"
		"\tREADBUFMA <device> <bytes_count> <metadata_capacity> <frames> "
		"[overrun_policy]\n"
		"\t\tRead raw data and its capture-associated metadata\n"
		"\tREADBUFMSTAT <device> <status_capacity>\n"
		"\t\tRead the open metadata buffer's provider status\n"
		"\tCANCELBUFM <device>\n"
		"\t\tCancel and restore the provider session without closing its buffer\n"
		"\tWRITEBUF <device> <bytes_count>\n"
		"\t\tWrite raw data to the specified device\n"
		"\tGETTRIG <device>\n"
		"\t\tGet the name of the trigger used by the specified device\n"
		"\tSETTRIG <device> [<trigger>]\n"
		"\t\tSet the trigger to use for the specified device\n"
		"\tSET <device> BUFFERS_COUNT <count>\n"
		"\t\tSet the number of kernel buffers for the specified device\n");
		YYACCEPT;
	}
	| VERSION END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		char buf[128];
		snprintf(buf, sizeof(buf), "%u.%u.%-7.7s\n", LIBIIO_VERSION_MAJOR,
						LIBIIO_VERSION_MINOR, LIBIIO_VERSION_GIT);
		output(pdata, buf);
		YYACCEPT;
	}
	| PRINT END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		const char *xml = iio_context_get_xml(pdata->ctx);
		if (!pdata->verbose) {
			char buf[128];
			snprintf(buf, sizeof(buf), "%lu\n", (unsigned long) strlen(xml));
			output(pdata, buf);
		}
		output(pdata, xml);
		output(pdata, "\n");
		YYACCEPT;
	}
	| ZPRINT END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (pdata->xml_zstd) {
			if (!pdata->verbose) {
				char buf[128];
				snprintf(buf, sizeof(buf), "%lu\n", (unsigned long)pdata->xml_zstd_len);
				output(pdata, buf);
			}
			if (write_all(pdata, pdata->xml_zstd, pdata->xml_zstd_len) <= 0)
				pdata->stop = true;
			output(pdata, "\n");
			YYACCEPT;
		} else {
			char buf[128];
			snprintf(buf, sizeof(buf), "%d\n", -EINVAL);
			output(pdata, buf);
			YYABORT;
		}
	}
	| TIMEOUT SPACE WORD END {
		char *word = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		unsigned int timeout = (unsigned int) atoi(word);
		int ret = set_timeout(pdata, timeout);
		free(word);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| OPEN SPACE DEVICE SPACE WORD SPACE WORD SPACE CYCLIC END {
		char *nb = $5, *mask = $7;
		struct parser_pdata *pdata = yyget_extra(scanner);
		unsigned long samples_count = atol(nb);
		int ret = open_dev(pdata, $3, samples_count, mask, true);
		free(nb);
		free(mask);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| OPEN SPACE DEVICE SPACE WORD SPACE WORD END {
		char *nb = $5, *mask = $7;
		struct parser_pdata *pdata = yyget_extra(scanner);
		unsigned long samples_count = atol(nb);
		int ret = open_dev(pdata, $3, samples_count, mask, false);
		free(nb);
		free(mask);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| OPENM SPACE DEVICE SPACE WORD SPACE WORD SPACE WORD END {
		char *size = $5, *mask = $7, *request_bytes = $9;
		struct parser_pdata *pdata = yyget_extra(scanner);
		int ret = open_dev_with_metadata(pdata, $3, atol(size), mask,
			strtoul(request_bytes, NULL, 10));
		free(size);
		free(mask);
		free(request_bytes);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| CLOSE SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		int ret = close_dev(pdata, $3);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (read_dev_attr(pdata, $3, NULL, IIO_ATTR_TYPE_DEVICE) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE WORD END {
		char *attr = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_dev_attr(pdata, $3, attr, IIO_ATTR_TYPE_DEVICE);
		free(attr);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE DEBUG_ATTR END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (read_dev_attr(pdata, $3, NULL, IIO_ATTR_TYPE_DEBUG) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE DEBUG_ATTR SPACE WORD END {
		char *attr = $7;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_dev_attr(pdata, $3, attr, IIO_ATTR_TYPE_DEBUG);
		free(attr);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE BUFFER_ATTR END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (read_dev_attr(pdata, $3, NULL, IIO_ATTR_TYPE_BUFFER) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE BUFFER_ATTR SPACE WORD END {
		char *attr = $7;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_dev_attr(pdata, $3, attr, IIO_ATTR_TYPE_BUFFER);
		free(attr);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE IN_OUT SPACE CHANNEL END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (read_chn_attr(pdata, $7, NULL) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READ SPACE DEVICE SPACE IN_OUT SPACE CHANNEL SPACE WORD END {
		char *attr = $9;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_chn_attr(pdata, $7, attr);
		free(attr);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READBUF SPACE DEVICE SPACE WORD END {
		char *len = $5;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = rw_dev(pdata, $3, nb, false);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READBUFM SPACE DEVICE SPACE WORD SPACE WORD END {
		char *len = $5;
		char *metadata_capacity = $7;
		unsigned long nb = strtoul(len, NULL, 10);
		unsigned long cap = strtoul(metadata_capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = rw_dev_with_metadata(pdata, $3, nb, cap);
		free(len);
		free(metadata_capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READBUFMA SPACE DEVICE SPACE WORD SPACE WORD SPACE WORD END {
		char *len = $5;
		char *metadata_capacity = $7;
		char *frames = $9;
		unsigned long nb = strtoul(len, NULL, 10);
		unsigned long cap = strtoul(metadata_capacity, NULL, 10);
		unsigned long count = strtoul(frames, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = rw_dev_with_metadata_async(pdata, $3, nb, cap, count,
			IIO_BUFFER_METADATA_OVERRUN_DROP_BACKLOG);
		free(len);
		free(metadata_capacity);
		free(frames);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READBUFMA SPACE DEVICE SPACE WORD SPACE WORD SPACE WORD SPACE WORD END {
		char *len = $5;
		char *metadata_capacity = $7;
		char *frames = $9;
		char *policy = $11;
		unsigned long nb = strtoul(len, NULL, 10);
		unsigned long cap = strtoul(metadata_capacity, NULL, 10);
		unsigned long count = strtoul(frames, NULL, 10);
		unsigned long mode = strtoul(policy, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = rw_dev_with_metadata_async(pdata, $3, nb, cap, count,
			(enum iio_buffer_metadata_overrun_policy)mode);
		free(len);
		free(metadata_capacity);
		free(frames);
		free(policy);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READBUFMSTAT SPACE DEVICE SPACE WORD END {
		char *status_capacity = $5;
		unsigned long cap = strtoul(status_capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_buffer_metadata_status(pdata, $3, cap);
		free(status_capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| READSCAN SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan(pdata, $3);
		if (ret < 0) {
			char response[32];
			int length = snprintf(response, sizeof(response), "%ld\n", (long)ret);
			write_all(pdata, response, length);
			YYABORT;
		} else
			YYACCEPT;
	}
	| CANCELBUFM SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		int ret = cancel_buffer_metadata(pdata, $3);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| PROC60CLAIM SPACE WORD SPACE WORD SPACE WORD END {
		int ret = processed_scan_reservation(yyget_extra(scanner), SPF_PROC_CLAIM, $3, $5, $7);
		free($3); free($5); free($7);
		if (ret < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60IDLE SPACE WORD SPACE WORD SPACE WORD END {
		int ret = processed_scan_reservation(yyget_extra(scanner), SPF_PROC_IDLE, $3, $5, $7);
		free($3); free($5); free($7);
		if (ret < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60RELEASE SPACE WORD SPACE WORD SPACE WORD END {
		int ret = processed_scan_reservation(yyget_extra(scanner), SPF_PROC_RELEASE, $3, $5, $7);
		free($3); free($5); free($7);
		if (ret < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60GEOM END {
		if (processed_scan_geometry(yyget_extra(scanner)) < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60CAPS END {
		if (processed_scan_command(yyget_extra(scanner), false, NULL) < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60CHECK SPACE WORD END {
		ssize_t ret = processed_scan_command(yyget_extra(scanner), true, $3);
		free($3);
		if (ret < 0) YYABORT;
		YYACCEPT;
	}
	| PROC60RUN SPACE WORD END {
		ssize_t ret = processed_scan_command(yyget_extra(scanner), false, $3);
		free($3);
		if (ret < 0) YYABORT;
		YYACCEPT;
	}
	| SCANCAPS SPACE WORD END {
		char *capacity = $3;
		size_t cap = strtoul(capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, cap, 0);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SCANCAPS2 SPACE WORD END {
		char *capacity = $3;
		size_t cap = strtoul(capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, cap, 2);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SCANCAPS5 SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), 5);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS7 SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), 7);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTATUS7 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, false, 7);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTOP7 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, true, 7);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS8 SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), 8);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS8RX1 SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), SPF_SCAN_TARGET_DWELL_RX1_CAPS);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTATUS8 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, false, 8);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTOP8 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, true, 8);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS6 SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), 6);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTATUS6 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, false, 6);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTOP6 SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, true, 6);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS5M SPACE WORD END {
		char *capacity = $3;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, strtoul(capacity, NULL, 10), 0x105);
		free(capacity);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTATUS SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, false, 5);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANSTOP SPACE DEVICE SPACE WORD END {
		char *size = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_control(pdata, $3, strcmp(size, "48") ? 0 : 48, true, 5);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANCAPS4 SPACE WORD END {
		char *capacity = $3;
		size_t cap = strtoul(capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, cap, 4);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SCANCAPS3 SPACE WORD END {
		char *capacity = $3;
		size_t cap = strtoul(capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_capabilities(pdata, cap, 3);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SCANTIME SPACE DEVICE SPACE WORD END {
		char *size = $5;
		size_t bytes = strcmp(size, "48") ? 0 : 48;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_time(pdata, $3, bytes);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANTIMECAPS END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		read_adaptive_scan_time_capabilities(pdata);
		YYACCEPT;
	}
	| SCANDIAG SPACE DEVICE SPACE WORD END {
		char *size = $5;
		size_t bytes = strcmp(size, "16") ? 0 : 16;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_diagnostics(pdata, $3, bytes);
		free(size);
		if (ret < 0) YYABORT; else YYACCEPT;
	}
	| SCANFEEDBACK SPACE DEVICE SPACE WORD END {
		char *size = $5;
		size_t bytes = strtoul(size, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = submit_adaptive_scan_feedback(pdata, $3, bytes);
		free(size);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SCANACK SPACE DEVICE SPACE WORD END {
		char *capacity = $5;
		size_t cap = strtoul(capacity, NULL, 10);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = read_adaptive_scan_ack(pdata, $3, cap);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| DRAINBUFM SPACE DEVICE SPACE WORD END {
		char *capacity = $5;
		const char *digit = capacity;
		size_t cap = 0;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret;
		/* Bound during parsing, including on 32-bit ARM. Reject signs,
		 * suffixes and overflow without narrowing an unchecked strtoul. */
		while (digit && *digit >= '0' && *digit <= '9' && cap <= 65536U)
			cap = cap * 10U + (unsigned int)(*digit++ - '0');
		if (!digit || *digit || !cap || cap > 65536U)
			cap = 0;
		ret = drain_buffer_metadata(pdata, $3, cap);
		free(capacity);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| FEEDBACKBUFM SPACE DEVICE SPACE WORD END {
		struct parser_pdata *pdata=yyget_extra(scanner);
		int ret=submit_metadata_feedback(pdata,$3,$5);
		free($5);
		if (ret<0) YYABORT;
		else YYACCEPT;
	}
	| WRITEBUF SPACE DEVICE SPACE WORD END {
		char *len = $5;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = rw_dev(pdata, $3, nb, true);

		/* Discard additional data */
		yyclearin;

		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE WORD END {
		char *len = $5;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, NULL, nb, IIO_ATTR_TYPE_DEVICE);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE WORD SPACE WORD END {
		char *attr = $5, *len = $7;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, attr, nb, IIO_ATTR_TYPE_DEVICE);
		free(attr);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE DEBUG_ATTR SPACE WORD END {
		char *len = $7;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, NULL, nb, IIO_ATTR_TYPE_DEBUG);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE DEBUG_ATTR SPACE WORD SPACE WORD END {
		char *attr = $7, *len = $9;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, attr, nb, IIO_ATTR_TYPE_DEBUG);
		free(attr);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE BUFFER_ATTR SPACE WORD END {
		char *len = $7;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, NULL, nb, IIO_ATTR_TYPE_BUFFER);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE BUFFER_ATTR SPACE WORD SPACE WORD END {
		char *attr = $7, *len = $9;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_dev_attr(pdata, $3, attr, nb, IIO_ATTR_TYPE_BUFFER);
		free(attr);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE IN_OUT SPACE CHANNEL SPACE WORD END {
		char *len = $9;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_chn_attr(pdata, $7, NULL, nb);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| WRITE SPACE DEVICE SPACE IN_OUT SPACE CHANNEL SPACE WORD SPACE WORD END {
		char *attr = $9, *len = $11;
		unsigned long nb = atol(len);
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = write_chn_attr(pdata, $7, attr, nb);
		free(attr);
		free(len);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SETTRIG SPACE DEVICE SPACE WORD END {
		char *trig = $5;
		struct parser_pdata *pdata = yyget_extra(scanner);
		ssize_t ret = set_trigger(pdata, $3, trig);
		free(trig);
		if (ret < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SETTRIG SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (set_trigger(pdata, $3, NULL) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| GETTRIG SPACE DEVICE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (get_trigger(pdata, $3) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| SET SPACE DEVICE SPACE BUFFERS_COUNT SPACE VALUE END {
		struct parser_pdata *pdata = yyget_extra(scanner);
		if (set_buffers_count(pdata, $3, $7) < 0)
			YYABORT;
		else
			YYACCEPT;
	}
	| error END {
		yyclearin;
		yyerrok;
		YYACCEPT;
	}
	;

%%

void yyerror(yyscan_t scanner, const char *msg)
{
	struct parser_pdata *pdata = yyget_extra(scanner);
	if (pdata->verbose) {
		output(pdata, "ERROR: ");
		output(pdata, msg);
		output(pdata, "\n");
	} else {
		char buf[128];
		snprintf(buf, sizeof(buf), "%i\n", -EINVAL);
		output(pdata, buf);
	}
}

ssize_t yy_input(yyscan_t scanner, char *buf, size_t max_size)
{
	struct parser_pdata *pdata = yyget_extra(scanner);
	ssize_t ret;

	ret = read_line(pdata, buf, max_size);
	if (ret < 0)
		return ret;
	if (ret == 0)
		return -EIO;

	if ((size_t) ret == max_size)
		buf[max_size - 1] = '\0';

	return ret;
}
