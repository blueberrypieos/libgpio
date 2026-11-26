/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */

#include <errno.h>
#include <string.h>

#include "internal.h"

_Static_assert(kPieGPIOABIVersion == 1, "GPIO ABI version");
_Static_assert(PIE_GPIO_MAX_LINES == kPieGPIOMaxLines, "GPIO request capacity");
_Static_assert(PIE_GPIO_NAME_SIZE == kPieGPIONameSize, "GPIO name capacity");
_Static_assert(PIE_GPIO_DIRECTION_AS_IS == 1, "GPIO direction as is");
_Static_assert(PIE_GPIO_DIRECTION_INPUT == 2, "GPIO direction input");
_Static_assert(PIE_GPIO_DIRECTION_OUTPUT == 3, "GPIO direction output");
_Static_assert(PIE_GPIO_EDGE_NONE == 1, "GPIO no edges");
_Static_assert(PIE_GPIO_EDGE_RISING == 2, "GPIO rising edges");
_Static_assert(PIE_GPIO_EDGE_FALLING == 3, "GPIO falling edges");
_Static_assert(PIE_GPIO_EDGE_BOTH == 4, "GPIO both edges");
_Static_assert(PIE_GPIO_BIAS_AS_IS == 1, "GPIO bias as is");
_Static_assert(PIE_GPIO_BIAS_UNKNOWN == 2, "GPIO bias unknown");
_Static_assert(PIE_GPIO_BIAS_DISABLED == 3, "GPIO bias disabled");
_Static_assert(PIE_GPIO_BIAS_PULL_UP == 4, "GPIO pull up");
_Static_assert(PIE_GPIO_BIAS_PULL_DOWN == 5, "GPIO pull down");
_Static_assert(PIE_GPIO_DRIVE_PUSH_PULL == 1, "GPIO push pull");
_Static_assert(PIE_GPIO_DRIVE_OPEN_DRAIN == 2, "GPIO open drain");
_Static_assert(PIE_GPIO_DRIVE_OPEN_SOURCE == 3, "GPIO open source");
_Static_assert(PIE_GPIO_CLOCK_MONOTONIC == 1, "GPIO monotonic clock");
_Static_assert(PIE_GPIO_CLOCK_REALTIME == 2, "GPIO realtime clock");
_Static_assert(PIE_GPIO_CLOCK_HTE == 3, "GPIO HTE clock");
_Static_assert((int)PIE_GPIO_INFO_REQUESTED == (int)kPieGPIOLineRequested, "GPIO requested event");
_Static_assert((int)PIE_GPIO_INFO_RELEASED == (int)kPieGPIOLineReleased, "GPIO released event");
_Static_assert((int)PIE_GPIO_INFO_CONFIG_CHANGED == (int)kPieGPIOLineConfigChanged, "GPIO config event");
_Static_assert((int)PIE_GPIO_EDGE_EVENT_RISING == (int)kPieGPIORisingEdge, "GPIO rising event");
_Static_assert((int)PIE_GPIO_EDGE_EVENT_FALLING == (int)kPieGPIOFallingEdge, "GPIO falling event");

int
line_info_from_abi(const PieGPIOLineInfo *abi, struct pie_gpio_line_info *info)
{
	if (abi->version != kPieGPIOABIVersion || abi->size != sizeof(*abi)) {
		errno = ENOTSUP;
		return -1;
	}
	memset(info, 0, sizeof(*info));
	info->offset = abi->offset;
	info->used = (abi->flags & kPieGPIOLineUsed) != 0;
	memcpy(info->name, abi->name, sizeof(info->name) - 1);
	memcpy(info->consumer, abi->consumer, sizeof(info->consumer) - 1);
	info->settings.direction = abi->settings.direction;
	info->settings.edge = abi->settings.edge;
	info->settings.bias = abi->settings.bias;
	info->settings.drive = abi->settings.drive;
	info->settings.clock = abi->settings.clock;
	info->settings.active_low = abi->settings.activeLow != 0;
	info->settings.debounce_us = abi->settings.debounceUs;
	return 0;
}

int
request_to_abi(const struct pie_gpio_request_config *config, PieGPIORequest *abi, bool reconfigure)
{
	if (config == NULL || config->num_lines == 0 || config->num_lines > PIE_GPIO_MAX_LINES ||
	    config->offsets == NULL || config->settings == NULL) {
		errno = EINVAL;
		return -1;
	}
	memset(abi, 0, sizeof(*abi));
	abi->version = kPieGPIOABIVersion;
	abi->size = sizeof(*abi);
	abi->numLines = config->num_lines;
	if (!reconfigure) {
		if (config->consumer != NULL) {
			strlcpy(abi->consumer, config->consumer, sizeof(abi->consumer));
		}
		abi->eventBufferSize = config->event_buffer_size;
	}
	for (unsigned int i = 0; i < config->num_lines; i++) {
		const struct pie_gpio_line_settings *s = &config->settings[i];
		PieGPIOLineSettings *out = &abi->settings[i];
		if (s->direction < PIE_GPIO_DIRECTION_AS_IS || s->direction > PIE_GPIO_DIRECTION_OUTPUT ||
		    s->edge < PIE_GPIO_EDGE_NONE || s->edge > PIE_GPIO_EDGE_BOTH ||
		    s->bias < PIE_GPIO_BIAS_AS_IS || s->bias > PIE_GPIO_BIAS_PULL_DOWN ||
		    s->drive < PIE_GPIO_DRIVE_PUSH_PULL || s->drive > PIE_GPIO_DRIVE_OPEN_SOURCE ||
		    s->clock < PIE_GPIO_CLOCK_MONOTONIC || s->clock > PIE_GPIO_CLOCK_HTE) {
			errno = EINVAL;
			return -1;
		}
		for (unsigned int j = 0; j < i; j++) {
			if (config->offsets[i] == config->offsets[j]) {
				errno = EINVAL;
				return -1;
			}
		}
		abi->offsets[i] = config->offsets[i];
		out->direction = (uint8_t)s->direction;
		out->edge = (uint8_t)s->edge;
		out->bias = (uint8_t)s->bias;
		out->drive = (uint8_t)s->drive;
		out->clock = (uint8_t)s->clock;
		out->activeLow = s->active_low;
		out->output = s->output_value;
		out->debounceUs = s->debounce_us;
	}
	return 0;
}

EXPORT const char *
pie_gpio_version(void)
{
	return "1";
}
