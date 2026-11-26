/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */
/*
 * <piegpio.h>: piegpio.kext's chip and request clients for PIE.
 * Functions that can fail return -1, or NULL for constructors, and set errno.
 * Use one thread at a time per object. A request survives its chip closing.
 * Returned strings belong to their object and last until it is closed.
 * Pass live, non-NULL objects unless a function explicitly accepts NULL.
 * Objects and their descriptors must not be used after fork in the child.
 * Open new objects in the child. Do not close or read the borrowed descriptors.
 */

#ifndef PIEGPIO_LIB_H
#define PIEGPIO_LIB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIE_GPIO_MAX_LINES 64
#define PIE_GPIO_NAME_SIZE 32

enum { PIE_GPIO_DIRECTION_AS_IS = 1, PIE_GPIO_DIRECTION_INPUT, PIE_GPIO_DIRECTION_OUTPUT };
enum { PIE_GPIO_EDGE_NONE = 1, PIE_GPIO_EDGE_RISING, PIE_GPIO_EDGE_FALLING, PIE_GPIO_EDGE_BOTH };
enum { PIE_GPIO_BIAS_AS_IS = 1, PIE_GPIO_BIAS_UNKNOWN, PIE_GPIO_BIAS_DISABLED,
       PIE_GPIO_BIAS_PULL_UP, PIE_GPIO_BIAS_PULL_DOWN };
enum { PIE_GPIO_DRIVE_PUSH_PULL = 1, PIE_GPIO_DRIVE_OPEN_DRAIN, PIE_GPIO_DRIVE_OPEN_SOURCE };
enum { PIE_GPIO_CLOCK_MONOTONIC = 1, PIE_GPIO_CLOCK_REALTIME, PIE_GPIO_CLOCK_HTE };
enum { PIE_GPIO_INFO_REQUESTED = 1, PIE_GPIO_INFO_RELEASED, PIE_GPIO_INFO_CONFIG_CHANGED };
enum { PIE_GPIO_EDGE_EVENT_RISING = 1, PIE_GPIO_EDGE_EVENT_FALLING };

struct pie_gpio_chip;
struct pie_gpio_request;

/* Set every enum field explicitly. Zero is not a default setting. */
struct pie_gpio_line_settings {
	int direction, edge, bias, drive, clock;
	bool active_low;
	bool output_value;              /* First logical output value. */
	uint32_t debounce_us;
};

struct pie_gpio_line_info {
	unsigned int offset;
	bool used;
	char name[PIE_GPIO_NAME_SIZE];      /* Empty if unnamed. */
	char consumer[PIE_GPIO_NAME_SIZE];  /* Empty if none. */
	struct pie_gpio_line_settings settings; /* output_value is unused. */
};

struct pie_gpio_info_event {
	uint64_t timestamp_ns;          /* Monotonic. */
	int type;                      /* PIE_GPIO_INFO_*. */
	struct pie_gpio_line_info info;
};

struct pie_gpio_edge_event {
	uint64_t timestamp_ns;          /* The line's clock. */
	int type;                      /* PIE_GPIO_EDGE_EVENT_*. */
	unsigned int offset;
	uint64_t seqno, line_seqno;
};

struct pie_gpio_request_config {
	const char *consumer;           /* NULL or empty: none. Truncated to 31 bytes. */
	unsigned int event_buffer_size; /* Zero: the kernel's default. */
	unsigned int num_lines;         /* 1..PIE_GPIO_MAX_LINES. */
	const unsigned int *offsets;    /* num_lines distinct offsets, in value-bit order. */
	const struct pie_gpio_line_settings *settings; /* num_lines settings. */
};

/* Allocate a NULL-terminated array of names sorted by chip number, even with no chips.
 * Return their count, or -1 on error. */
int pie_gpio_chip_names(char ***names);
/* Free the names and array returned by pie_gpio_chip_names. NULL is accepted. */
void pie_gpio_free_names(char **names, int count);
/* Accept gpiochipN, N, or a path ending in /gpiochipN. No device node is needed.
 * Invalid names give ENODEV. Absent chips give ENOENT. NULL gives EINVAL. */
struct pie_gpio_chip *pie_gpio_chip_open(const char *name);
/* Release the chip, its watches and descriptor. NULL is accepted. */
void pie_gpio_chip_close(struct pie_gpio_chip *chip);
/* Return gpiochipN. */
const char *pie_gpio_chip_name(struct pie_gpio_chip *chip);
/* Return the controller's label, or an empty string if absent. */
const char *pie_gpio_chip_label(struct pie_gpio_chip *chip);
/* Return the controller's line count. */
unsigned int pie_gpio_chip_num_lines(struct pie_gpio_chip *chip);
/* Return NULL if unnamed or out of range. */
const char *pie_gpio_chip_line_name(struct pie_gpio_chip *chip, unsigned int offset);
/* Return the first matching offset, or -1 with ENOENT. */
int pie_gpio_chip_line_offset(struct pie_gpio_chip *chip, const char *name);
/* Read current line information. Anyone may open a chip and read it. */
int pie_gpio_chip_line_info(struct pie_gpio_chip *chip, unsigned int offset, struct pie_gpio_line_info *info);
/* Watch the line and return its current information. An existing watch gives EBUSY. */
int pie_gpio_chip_watch_line(struct pie_gpio_chip *chip, unsigned int offset, struct pie_gpio_line_info *info);
/* Stop watching the line. An unwatched line gives EBUSY. Queued events remain. */
int pie_gpio_chip_unwatch_line(struct pie_gpio_chip *chip, unsigned int offset);
/* Borrow a descriptor readable by poll, select or kevent while info events wait. */
int pie_gpio_chip_fd(struct pie_gpio_chip *chip);
/* Return 1 if ready, 0 on timeout, -1 on error. Negative timeouts wait forever.
 * An interrupted wait returns -1 with errno EINTR. */
int pie_gpio_chip_wait_info_event(struct pie_gpio_chip *chip, int64_t timeout_ns);
/* Block for one info event, as Linux's read on a chip fd does. Return 0 on success.
 * An interrupted wait returns -1 with errno EINTR before an event is read.
 * A cleanup error after reading an event is reported on the next wait or read. */
int pie_gpio_chip_read_info_event(struct pie_gpio_chip *chip, struct pie_gpio_info_event *event);

/* Request the lines. Root or group gpio is required. Close releases them.
 * Unsupported settings give EOPNOTSUPP, invalid settings EINVAL, busy lines EBUSY,
 * a caller who is neither root nor in group gpio EACCES. Every function that talks
 * to the kernel gives ENOTSUP if the kernel's GPIO interface version differs.
 * Empty consumers are passed to the kernel, which currently reports "?". */
struct pie_gpio_request *pie_gpio_request_lines(struct pie_gpio_chip *chip, const struct pie_gpio_request_config *config);
/* Release the lines and descriptor. NULL is accepted. Hardware settings remain. */
void pie_gpio_request_release(struct pie_gpio_request *request);
/* Return the request's gpiochipN name, even after its chip closes. */
const char *pie_gpio_request_chip_name(struct pie_gpio_request *request);
/* Return the number of lines in the request. */
unsigned int pie_gpio_request_num_lines(struct pie_gpio_request *request);
/* Copy at most max offsets in request order and return the count copied.
 * A NULL offsets buffer copies zero offsets. */
unsigned int pie_gpio_request_offsets(struct pie_gpio_request *request, unsigned int *offsets, unsigned int max);
/* Bit i names the request's i-th line. Values are logical, with active_low applied.
 * Zero masks are allowed. Bits outside the request give EINVAL. */
int pie_gpio_request_get_values(struct pie_gpio_request *request, uint64_t mask, uint64_t *values);
/* Set selected logical values. Selecting an input gives EPERM. */
int pie_gpio_request_set_values(struct pie_gpio_request *request, uint64_t mask, uint64_t values);
/* Require the same offsets in the same order, otherwise EINVAL.
 * Ignore consumer and event_buffer_size. The event queue and sequence numbers persist. */
int pie_gpio_request_reconfigure(struct pie_gpio_request *request, const struct pie_gpio_request_config *config);
/* Borrow a descriptor readable while edge events wait. Do not read or close it. */
int pie_gpio_request_fd(struct pie_gpio_request *request);
/* Return 1 if ready, 0 on timeout, -1 on error. Negative timeouts wait forever.
 * An interrupted wait returns -1 with errno EINTR. */
int pie_gpio_request_wait_edge_events(struct pie_gpio_request *request, int64_t timeout_ns);
/* Block for at least one event, then copy queued events up to max and return their count.
 * max must be 1..INT_MAX. Sequence gaps indicate events dropped by the kernel.
 * An interrupted wait before any event is read returns -1 with errno EINTR.
 * After any events are copied, a later error is reported on the next wait or read. */
int pie_gpio_request_read_edge_events(struct pie_gpio_request *request, struct pie_gpio_edge_event *events, size_t max);

/* Return "1". */
const char *pie_gpio_version(void);

#ifdef __cplusplus
}
#endif

#endif
