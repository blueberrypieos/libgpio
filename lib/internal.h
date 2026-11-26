/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */

#ifndef PIEGPIO_INTERNAL_H
#define PIEGPIO_INTERNAL_H

#include <IOKit/IOKitLib.h>
#include <IOKit/IODataQueueClient.h>
#include <pie/PieGPIO.h>

#include "piegpio.h"

#define EXPORT __attribute__((visibility("default")))

struct pie_gpio_queue {
	IODataQueueMemory *memory;
	mach_vm_address_t address;
	mach_vm_size_t size;
	mach_port_t port;
	int kq;
	int pending_error;
	bool send;
	bool mapped;
	bool registered;
};

struct pie_gpio_chip {
	char name[PIE_GPIO_NAME_SIZE];
	char *label;
	unsigned int num_lines;
	char (*names)[PIE_GPIO_NAME_SIZE];
	io_service_t service;
	io_connect_t conn;
	struct pie_gpio_queue queue;
};

struct pie_gpio_request {
	char chip_name[PIE_GPIO_NAME_SIZE];
	unsigned int num_lines;
	unsigned int offsets[PIE_GPIO_MAX_LINES];
	io_connect_t conn;
	struct pie_gpio_queue queue;
};

int errno_for(kern_return_t kr);
int queue_open(struct pie_gpio_queue *q, io_connect_t conn);
void queue_close(struct pie_gpio_queue *q, io_connect_t conn);
int queue_wait(struct pie_gpio_queue *q, int64_t timeout_ns);
int queue_take(struct pie_gpio_queue *q, void *event, uint32_t size);
int line_info_from_abi(const PieGPIOLineInfo *abi, struct pie_gpio_line_info *info);
int request_to_abi(const struct pie_gpio_request_config *config, PieGPIORequest *abi, bool reconfigure);

#endif
