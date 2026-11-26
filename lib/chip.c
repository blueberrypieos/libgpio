/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <CoreFoundation/CoreFoundation.h>

#include "internal.h"

static bool
chip_name(const char *path, char *name, size_t size)
{
	const char *base = strrchr(path, '/');
	const char *digits = base != NULL ? base + 1 : path;
	uint64_t number = 0;

	if (strncmp(digits, "gpiochip", 8) == 0) {
		digits += 8;
	} else if (base != NULL) {
		return false;
	}
	if (*digits == '\0') {
		return false;
	}
	for (const char *p = digits; *p != '\0'; p++) {
		if (*p < '0' || *p > '9' || number > (UINT32_MAX - (unsigned int)(*p - '0')) / 10) {
			return false;
		}
		number = number * 10 + (unsigned int)(*p - '0');
	}
	int n = snprintf(name, size, "gpiochip%u", (unsigned int)number);
	return n >= 0 && (size_t)n < size;
}

static io_service_t
chip_service(const char *path, char *name, size_t size)
{
	CFMutableDictionaryRef match, props;
	CFStringRef value;
	io_service_t service;

	if (path == NULL) {
		errno = EINVAL;
		return IO_OBJECT_NULL;
	}
	if (!chip_name(path, name, size)) {
		errno = ENODEV;
		return IO_OBJECT_NULL;
	}
	match = IOServiceMatching(kPieGPIOControllerClass);
	props = CFDictionaryCreateMutable(NULL, 1, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);
	value = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
	if (match == NULL || props == NULL || value == NULL) {
		if (match != NULL) {
			CFRelease(match);
		}
		if (props != NULL) {
			CFRelease(props);
		}
		if (value != NULL) {
			CFRelease(value);
		}
		errno = ENOMEM;
		return IO_OBJECT_NULL;
	}
	CFDictionarySetValue(props, CFSTR(kPieGPIOChipNameKey), value);
	CFDictionarySetValue(match, CFSTR(kIOPropertyMatchKey), props);
	CFRelease(props);
	CFRelease(value);
	service = IOServiceGetMatchingService(kIOMainPortDefault, match);
	if (service == IO_OBJECT_NULL) {
		errno = ENOENT;
	}
	return service;
}

static bool
string_property(io_service_t service, CFStringRef key, char *buf, size_t size)
{
	CFTypeRef v = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	bool ok = v != NULL && CFGetTypeID(v) == CFStringGetTypeID() &&
	    CFStringGetCString((CFStringRef)v, buf, (CFIndex)size, kCFStringEncodingUTF8);
	if (v != NULL) {
		CFRelease(v);
	}
	return ok;
}

static int
by_number(const void *a, const void *b)
{
	const char *const *x = a, *const *y = b;
	unsigned long long nx = strtoull(*x + 8, NULL, 10);
	unsigned long long ny = strtoull(*y + 8, NULL, 10);
	return nx < ny ? -1 : nx > ny;
}

EXPORT int
pie_gpio_chip_names(char ***names)
{
	CFMutableDictionaryRef match;
	io_iterator_t it;
	io_service_t service;
	char **list = NULL;
	int count = 0, err;
	kern_return_t kr;

	if (names == NULL) {
		errno = EINVAL;
		return -1;
	}
	*names = NULL;
	match = IOServiceMatching(kPieGPIOControllerClass);
	if (match == NULL) {
		errno = ENOMEM;
		return -1;
	}
	kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &it);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL) {
		char name[PIE_GPIO_NAME_SIZE], canonical[PIE_GPIO_NAME_SIZE];
		bool ok = string_property(service, CFSTR(kPieGPIOChipNameKey), name, sizeof(name));
		IOObjectRelease(service);
		if (!ok || !chip_name(name, canonical, sizeof(canonical)) || strcmp(name, canonical) != 0) {
			errno = EIO;
			goto fail;
		}
		if (count == INT_MAX || (size_t)count + 2 > SIZE_MAX / sizeof(*list)) {
			errno = EOVERFLOW;
			goto fail;
		}
		char **next = realloc(list, ((size_t)count + 2) * sizeof(*list));
		if (next == NULL) {
			errno = ENOMEM;
			goto fail;
		}
		list = next;
		list[count] = strdup(name);
		if (list[count] == NULL) {
			errno = ENOMEM;
			goto fail;
		}
		list[++count] = NULL;
	}
	IOObjectRelease(it);
	if (list == NULL) {
		list = calloc(1, sizeof(*list));
		if (list == NULL) {
			errno = ENOMEM;
			return -1;
		}
	}
	if (count > 1) {
		qsort(list, (size_t)count, sizeof(*list), by_number);
	}
	*names = list;
	return count;
fail:
	err = errno;
	IOObjectRelease(it);
	pie_gpio_free_names(list, count);
	errno = err;
	return -1;
}

EXPORT void
pie_gpio_free_names(char **names, int count)
{
	if (names != NULL) {
		for (int i = 0; i < count; i++) {
			free(names[i]);
		}
		free(names);
	}
}

static int
read_label(struct pie_gpio_chip *chip)
{
	CFTypeRef value = IORegistryEntryCreateCFProperty(chip->service, CFSTR(kPieGPIOChipLabelKey), NULL, 0);
	bool is_string = value != NULL && CFGetTypeID(value) == CFStringGetTypeID();
	CFIndex capacity = is_string ? CFStringGetMaximumSizeForEncoding(CFStringGetLength((CFStringRef)value),
	    kCFStringEncodingUTF8) : 0;
	int err = 0;

	if (capacity < 0 || capacity == LONG_MAX) {
		err = EOVERFLOW;
	} else {
		chip->label = calloc((size_t)capacity + 1, 1);
		if (chip->label == NULL) {
			err = ENOMEM;
		} else if (is_string && !CFStringGetCString((CFStringRef)value, chip->label, capacity + 1,
		    kCFStringEncodingUTF8)) {
			err = EIO;
		}
	}
	if (value != NULL) {
		CFRelease(value);
	}
	if (err != 0) {
		errno = err;
		return -1;
	}
	return 0;
}

static int
read_properties(struct pie_gpio_chip *chip)
{
	CFTypeRef count, names;
	int n = 0;

	if (read_label(chip) < 0) {
		return -1;
	}
	count = IORegistryEntryCreateCFProperty(chip->service, CFSTR(kPieGPIOLineCountKey), NULL, 0);
	bool ok = count != NULL && CFGetTypeID(count) == CFNumberGetTypeID() &&
	    CFNumberGetValue((CFNumberRef)count, kCFNumberIntType, &n);
	if (count != NULL) {
		CFRelease(count);
	}
	if (!ok || n <= 0 || n > PIE_GPIO_MAX_LINES) {
		errno = ENOTSUP;
		return -1;
	}
	chip->num_lines = (unsigned int)n;
	chip->names = calloc(chip->num_lines, sizeof(*chip->names));
	if (chip->names == NULL) {
		errno = ENOMEM;
		return -1;
	}
	names = IORegistryEntryCreateCFProperty(chip->service, CFSTR(kPieGPIOLineNamesKey), NULL, 0);
	if (names != NULL && CFGetTypeID(names) == CFArrayGetTypeID()) {
		CFIndex len = CFArrayGetCount((CFArrayRef)names);
		for (CFIndex i = 0; i < len && i < (CFIndex)chip->num_lines; i++) {
			CFTypeRef s = CFArrayGetValueAtIndex((CFArrayRef)names, i);
			if (s != NULL && CFGetTypeID(s) == CFStringGetTypeID()) {
				if (!CFStringGetCString((CFStringRef)s, chip->names[i], PIE_GPIO_NAME_SIZE,
				    kCFStringEncodingUTF8)) {
					chip->names[i][0] = '\0';
				}
			}
		}
	}
	if (names != NULL) {
		CFRelease(names);
	}
	return 0;
}

static int
line_info_call(struct pie_gpio_chip *chip, uint32_t selector, unsigned int offset,
    struct pie_gpio_line_info *info)
{
	PieGPIOLineInfo abi;
	uint64_t in = offset;
	size_t size = sizeof(abi);
	kern_return_t kr;

	if (chip == NULL || info == NULL || offset >= chip->num_lines) {
		errno = EINVAL;
		return -1;
	}
	memset(&abi, 0, sizeof(abi));
	kr = IOConnectCallMethod(chip->conn, selector, &in, 1, NULL, 0, NULL, NULL, &abi, &size);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	if (size != sizeof(abi)) {
		errno = ENOTSUP;
		return -1;
	}
	if (abi.offset != offset) {
		errno = EIO;
		return -1;
	}
	return line_info_from_abi(&abi, info);
}

EXPORT struct pie_gpio_chip *
pie_gpio_chip_open(const char *name)
{
	struct pie_gpio_chip *chip = calloc(1, sizeof(*chip));
	struct pie_gpio_line_info info;
	kern_return_t kr;
	int err;

	if (chip == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	chip->queue.kq = -1;
	chip->service = chip_service(name, chip->name, sizeof(chip->name));
	if (chip->service == IO_OBJECT_NULL || read_properties(chip) < 0) {
		goto fail;
	}
	kr = IOServiceOpen(chip->service, mach_task_self(), kPieGPIOChipClient, &chip->conn);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		goto fail;
	}
	if (line_info_call(chip, kPieGPIOGetLineInfo, 0, &info) < 0 || queue_open(&chip->queue, chip->conn) < 0) {
		goto fail;
	}
	return chip;
fail:
	err = errno;
	pie_gpio_chip_close(chip);
	errno = err;
	return NULL;
}

EXPORT void
pie_gpio_chip_close(struct pie_gpio_chip *chip)
{
	int err = errno;
	if (chip != NULL) {
		if (chip->conn != IO_OBJECT_NULL) {
			queue_close(&chip->queue, chip->conn);
			IOServiceClose(chip->conn);
		}
		if (chip->service != IO_OBJECT_NULL) {
			IOObjectRelease(chip->service);
		}
		free(chip->names);
		free(chip->label);
		free(chip);
	}
	errno = err;
}

EXPORT const char *
pie_gpio_chip_name(struct pie_gpio_chip *chip)
{
	return chip->name;
}

EXPORT const char *
pie_gpio_chip_label(struct pie_gpio_chip *chip)
{
	return chip->label;
}

EXPORT unsigned int
pie_gpio_chip_num_lines(struct pie_gpio_chip *chip)
{
	return chip->num_lines;
}

EXPORT const char *
pie_gpio_chip_line_name(struct pie_gpio_chip *chip, unsigned int offset)
{
	return offset < chip->num_lines && chip->names[offset][0] != '\0' ? chip->names[offset] : NULL;
}

EXPORT int
pie_gpio_chip_line_offset(struct pie_gpio_chip *chip, const char *name)
{
	if (chip == NULL || name == NULL) {
		errno = EINVAL;
		return -1;
	}
	for (unsigned int i = 0; i < chip->num_lines; i++) {
		if (chip->names[i][0] != '\0' && strcmp(chip->names[i], name) == 0) {
			return (int)i;
		}
	}
	errno = ENOENT;
	return -1;
}

EXPORT int
pie_gpio_chip_line_info(struct pie_gpio_chip *chip, unsigned int offset, struct pie_gpio_line_info *info)
{
	return line_info_call(chip, kPieGPIOGetLineInfo, offset, info);
}

EXPORT int
pie_gpio_chip_watch_line(struct pie_gpio_chip *chip, unsigned int offset, struct pie_gpio_line_info *info)
{
	return line_info_call(chip, kPieGPIOWatchLineInfo, offset, info);
}

EXPORT int
pie_gpio_chip_unwatch_line(struct pie_gpio_chip *chip, unsigned int offset)
{
	uint64_t in = offset;
	if (chip == NULL || offset >= chip->num_lines) {
		errno = EINVAL;
		return -1;
	}
	kern_return_t kr = IOConnectCallScalarMethod(chip->conn, kPieGPIOUnwatchLineInfo, &in, 1, NULL, NULL);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	return 0;
}

EXPORT int
pie_gpio_chip_fd(struct pie_gpio_chip *chip)
{
	if (chip == NULL) {
		errno = EINVAL;
		return -1;
	}
	return chip->queue.kq;
}

EXPORT int
pie_gpio_chip_wait_info_event(struct pie_gpio_chip *chip, int64_t timeout_ns)
{
	if (chip == NULL) {
		errno = EINVAL;
		return -1;
	}
	return queue_wait(&chip->queue, timeout_ns);
}

EXPORT int
pie_gpio_chip_read_info_event(struct pie_gpio_chip *chip, struct pie_gpio_info_event *event)
{
	PieGPIOInfoEvent abi;
	int n;

	if (chip == NULL || event == NULL) {
		errno = EINVAL;
		return -1;
	}
	while ((n = queue_take(&chip->queue, &abi, sizeof(abi))) == 0) {
		if (queue_wait(&chip->queue, -1) < 0) {
			return -1;
		}
	}
	if (n < 0) {
		return -1;
	}
	if (abi.info.offset >= chip->num_lines || abi.type < kPieGPIOLineRequested ||
	    abi.type > kPieGPIOLineConfigChanged) {
		errno = EIO;
		return -1;
	}
	struct pie_gpio_info_event decoded = { 0 };
	if (line_info_from_abi(&abi.info, &decoded.info) < 0) {
		return -1;
	}
	decoded.timestamp_ns = abi.timestampNs;
	decoded.type = (int)abi.type;
	*event = decoded;
	return 0;
}
