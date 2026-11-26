/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

EXPORT struct pie_gpio_request *
pie_gpio_request_lines(struct pie_gpio_chip *chip, const struct pie_gpio_request_config *config)
{
	struct pie_gpio_request *request;
	PieGPIORequest abi;
	kern_return_t kr;
	int err;

	if (chip == NULL) {
		errno = EINVAL;
		return NULL;
	}
	if (request_to_abi(config, &abi, false) < 0) {
		return NULL;
	}
	for (unsigned int i = 0; i < config->num_lines; i++) {
		if (config->offsets[i] >= chip->num_lines) {
			errno = EINVAL;
			return NULL;
		}
	}
	request = calloc(1, sizeof(*request));
	if (request == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	request->queue.kq = -1;
	strlcpy(request->chip_name, chip->name, sizeof(request->chip_name));
	request->num_lines = config->num_lines;
	memcpy(request->offsets, config->offsets, request->num_lines * sizeof(request->offsets[0]));
	kr = IOServiceOpen(chip->service, mach_task_self(), kPieGPIORequestClient, &request->conn);
	if (kr == kIOReturnSuccess) {
		kr = IOConnectCallStructMethod(request->conn, kPieGPIORequestLines, &abi, sizeof(abi), NULL, NULL);
	}
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		goto fail;
	}
	if (queue_open(&request->queue, request->conn) < 0) {
		goto fail;
	}
	return request;
fail:
	err = errno;
	pie_gpio_request_release(request);
	errno = err;
	return NULL;
}

EXPORT void
pie_gpio_request_release(struct pie_gpio_request *request)
{
	int err = errno;

	if (request != NULL) {
		if (request->conn != IO_OBJECT_NULL) {
			queue_close(&request->queue, request->conn);
			IOServiceClose(request->conn);
		}
		free(request);
	}
	errno = err;
}

EXPORT const char *
pie_gpio_request_chip_name(struct pie_gpio_request *request)
{
	return request->chip_name;
}

EXPORT unsigned int
pie_gpio_request_num_lines(struct pie_gpio_request *request)
{
	return request->num_lines;
}

EXPORT unsigned int
pie_gpio_request_offsets(struct pie_gpio_request *request, unsigned int *offsets, unsigned int max)
{
	unsigned int n = request->num_lines < max ? request->num_lines : max;

	if (offsets == NULL) {
		return 0;
	}
	if (n != 0) {
		memcpy(offsets, request->offsets, n * sizeof(*offsets));
	}
	return n;
}

static bool
valid_mask(struct pie_gpio_request *request, uint64_t mask)
{
	return request != NULL && (request->num_lines == 64 || (mask >> request->num_lines) == 0);
}

EXPORT int
pie_gpio_request_get_values(struct pie_gpio_request *request, uint64_t mask, uint64_t *values)
{
	uint64_t out = 0;
	uint32_t count = 1;
	kern_return_t kr;

	if (values == NULL || !valid_mask(request, mask)) {
		errno = EINVAL;
		return -1;
	}
	kr = IOConnectCallScalarMethod(request->conn, kPieGPIOGetValues, &mask, 1, &out, &count);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	if (count != 1 || (out & ~mask) != 0) {
		errno = EIO;
		return -1;
	}
	*values = out;
	return 0;
}

EXPORT int
pie_gpio_request_set_values(struct pie_gpio_request *request, uint64_t mask, uint64_t values)
{
	uint64_t in[2] = { mask, values };

	if (!valid_mask(request, mask)) {
		errno = EINVAL;
		return -1;
	}
	kern_return_t kr = IOConnectCallScalarMethod(request->conn, kPieGPIOSetValues, in, 2, NULL, NULL);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	return 0;
}

EXPORT int
pie_gpio_request_reconfigure(struct pie_gpio_request *request, const struct pie_gpio_request_config *config)
{
	PieGPIORequest abi;

	if (request == NULL || config == NULL || config->num_lines != request->num_lines ||
	    config->offsets == NULL ||
	    memcmp(config->offsets, request->offsets, request->num_lines * sizeof(*request->offsets)) != 0) {
		errno = EINVAL;
		return -1;
	}
	if (request_to_abi(config, &abi, true) < 0) {
		return -1;
	}
	kern_return_t kr = IOConnectCallStructMethod(request->conn, kPieGPIOReconfigureLines, &abi,
	    sizeof(abi), NULL, NULL);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	return 0;
}

EXPORT int
pie_gpio_request_fd(struct pie_gpio_request *request)
{
	if (request == NULL) {
		errno = EINVAL;
		return -1;
	}
	return request->queue.kq;
}

EXPORT int
pie_gpio_request_wait_edge_events(struct pie_gpio_request *request, int64_t timeout_ns)
{
	if (request == NULL) {
		errno = EINVAL;
		return -1;
	}
	return queue_wait(&request->queue, timeout_ns);
}

EXPORT int
pie_gpio_request_read_edge_events(struct pie_gpio_request *request, struct pie_gpio_edge_event *events,
    size_t max)
{
	PieGPIOEdgeEvent abi;
	size_t count = 0;
	int n;

	if (request == NULL || events == NULL || max == 0 || max > INT_MAX) {
		errno = EINVAL;
		return -1;
	}
	while ((n = queue_take(&request->queue, &abi, sizeof(abi))) == 0) {
		if (queue_wait(&request->queue, -1) < 0) {
			return -1;
		}
	}
	for (;;) {
		if (n < 0) {
			break;
		}
		bool found = false;
		for (unsigned int i = 0; i < request->num_lines; i++) {
			if (abi.offset == request->offsets[i]) {
				found = true;
				break;
			}
		}
		if (!found || (abi.type != kPieGPIORisingEdge && abi.type != kPieGPIOFallingEdge)) {
			errno = EIO;
			break;
		}
		events[count++] = (struct pie_gpio_edge_event) {
			.timestamp_ns = abi.timestampNs,
			.type = (int)abi.type,
			.offset = abi.offset,
			.seqno = abi.seqno,
			.line_seqno = abi.lineSeqno,
		};
		if (count == max || (n = queue_take(&request->queue, &abi, sizeof(abi))) == 0) {
			return (int)count;
		}
	}
	if (count != 0) {
		if (request->queue.pending_error == 0) {
			request->queue.pending_error = errno;
		}
		return (int)count;
	}
	return -1;
}
