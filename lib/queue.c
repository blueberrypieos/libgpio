/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The Blueberry Pie OS Authors
 */

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/event.h>
#include <mach/mach.h>

#include "internal.h"

int
errno_for(kern_return_t kr)
{
	switch (kr) {
	case kIOReturnSuccess:
		return 0;
	case kIOReturnBadArgument:
		return EINVAL;
	case kIOReturnBusy:
	case kIOReturnExclusiveAccess:
		return EBUSY;
	case kIOReturnNotPrivileged:
		return EACCES;
	case kIOReturnNotPermitted:
		return EPERM;
	case kIOReturnUnsupported:
		return EOPNOTSUPP;
	case kIOReturnNoMemory:
	case kIOReturnNoResources:
		return ENOMEM;
	case kIOReturnNotFound:
	case kIOReturnNoDevice:
	case kIOReturnNotReady:
		return ENODEV;
	case kIOReturnNotOpen:
		return EBADF;
	case kIOReturnTimeout:
		return ETIMEDOUT;
	default:
		return EIO;
	}
}

static int
notify(struct pie_gpio_queue *q)
{
	mach_msg_header_t msg;
	mach_msg_return_t kr;

	memset(&msg, 0, sizeof(msg));
	msg.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
	msg.msgh_size = sizeof(msg);
	msg.msgh_remote_port = q->port;
	kr = mach_msg(&msg, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(msg), 0, MACH_PORT_NULL, 0,
	    MACH_PORT_NULL);
	if (kr != MACH_MSG_SUCCESS && kr != MACH_SEND_TIMED_OUT) {
		errno = EIO;
		return -1;
	}
	return 0;
}

int
queue_open(struct pie_gpio_queue *q, io_connect_t conn)
{
	struct kevent ev;
	kern_return_t kr;
	int err;

	memset(q, 0, sizeof(*q));
	q->kq = -1;
	kr = IOConnectMapMemory64(conn, kPieGPIOEventQueue, mach_task_self(), &q->address, &q->size,
	    kIOMapAnywhere);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		return -1;
	}
	q->mapped = true;
	q->memory = (IODataQueueMemory *)(uintptr_t)q->address;
	if (q->address == 0 || q->size < offsetof(IODataQueueMemory, queue) || q->memory->queueSize == 0 ||
	    q->memory->queueSize > q->size - offsetof(IODataQueueMemory, queue)) {
		errno = ENOTSUP;
		goto fail;
	}
	q->port = IODataQueueAllocateNotificationPort();
	if (q->port == MACH_PORT_NULL) {
		errno = ENOMEM;
		goto fail;
	}
	kr = mach_port_insert_right(mach_task_self(), q->port, q->port, MACH_MSG_TYPE_MAKE_SEND);
	if (kr != KERN_SUCCESS) {
		errno = kr == KERN_RESOURCE_SHORTAGE || kr == KERN_NO_SPACE ? ENOMEM : EIO;
		goto fail;
	}
	q->send = true;
	kr = IOConnectSetNotificationPort(conn, kPieGPIOEventQueue, q->port, 0);
	if (kr != kIOReturnSuccess) {
		errno = errno_for(kr);
		goto fail;
	}
	q->registered = true;
	q->kq = kqueue();
	if (q->kq < 0 || fcntl(q->kq, F_SETFD, FD_CLOEXEC) < 0) {
		goto fail;
	}
	EV_SET(&ev, q->port, EVFILT_MACHPORT, EV_ADD | EV_ENABLE, 0, 0, NULL);
	if (kevent(q->kq, &ev, 1, NULL, 0, NULL) < 0) {
		goto fail;
	}
	if (IODataQueueDataAvailable(q->memory) && notify(q) < 0) {
		goto fail;
	}
	return 0;
fail:
	err = errno;
	queue_close(q, conn);
	errno = err;
	return -1;
}

void
queue_close(struct pie_gpio_queue *q, io_connect_t conn)
{
	int err = errno;

	if (q->registered) {
		IOConnectSetNotificationPort(conn, kPieGPIOEventQueue, MACH_PORT_NULL, 0);
	}
	if (q->kq >= 0) {
		close(q->kq);
	}
	if (q->port != MACH_PORT_NULL) {
		mach_port_mod_refs(mach_task_self(), q->port, MACH_PORT_RIGHT_RECEIVE, -1);
		if (q->send) {
			mach_port_deallocate(mach_task_self(), q->port);
		}
	}
	if (q->mapped) {
		IOConnectUnmapMemory64(conn, kPieGPIOEventQueue, mach_task_self(), q->address);
	}
	memset(q, 0, sizeof(*q));
	q->kq = -1;
	errno = err;
}

static int
drain(struct pie_gpio_queue *q)
{
	struct {
		mach_msg_header_t header;
		mach_msg_trailer_t trailer;
	} msg;
	struct kevent ev;
	struct timespec zero = { 0, 0 };

	for (;;) {
		memset(&msg, 0, sizeof(msg));
		mach_msg_return_t kr = mach_msg(&msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
		    sizeof(msg), q->port, 0, MACH_PORT_NULL);
		if (kr == MACH_RCV_TIMED_OUT) {
			break;
		}
		if (kr == MACH_RCV_INTERRUPTED) {
			continue;
		}
		if (kr != MACH_MSG_SUCCESS) {
			errno = EIO;
			return -1;
		}
	}
	int n;
	do {
		n = kevent(q->kq, NULL, 0, &ev, 1, &zero);
	} while (n < 0 && errno == EINTR);
	if (n < 0) {
		return -1;
	}
	if (n > 0 && (ev.flags & EV_ERROR)) {
		errno = ev.data != 0 ? (int)ev.data : EIO;
		return -1;
	}
	return 0;
}

static int
sync_readiness(struct pie_gpio_queue *q)
{
	if (drain(q) < 0) {
		return -1;
	}
	if (IODataQueueDataAvailable(q->memory)) {
		return notify(q);
	}
	return 0;
}

static int
report_pending_error(struct pie_gpio_queue *q)
{
	if (q->pending_error == 0) {
		return 0;
	}
	errno = q->pending_error;
	q->pending_error = 0;
	return -1;
}

int
queue_take(struct pie_gpio_queue *q, void *event, uint32_t size)
{
	uint32_t got = size;
	kern_return_t kr;

	if (report_pending_error(q) < 0) {
		return -1;
	}
	if (!IODataQueueDataAvailable(q->memory)) {
		return 0;
	}
	kr = IODataQueueDequeue(q->memory, event, &got);
	if (kr != kIOReturnSuccess) {
		errno = kr == kIOReturnNoSpace ? ENOTSUP : errno_for(kr);
		return -1;
	}
	if (!IODataQueueDataAvailable(q->memory) && sync_readiness(q) < 0) {
		q->pending_error = errno;
		if (IODataQueueDataAvailable(q->memory)) {
			(void)notify(q);
		}
	}
	if (got != size) {
		errno = ENOTSUP;
		return -1;
	}
	return 1;
}

int
queue_wait(struct pie_gpio_queue *q, int64_t timeout_ns)
{
	struct kevent ev;
	struct timespec started, now, ts, *tp;

	if (report_pending_error(q) < 0) {
		return -1;
	}
	if (IODataQueueDataAvailable(q->memory)) {
		return 1;
	}
	if (timeout_ns >= 0 && clock_gettime(CLOCK_MONOTONIC, &started) < 0) {
		return -1;
	}
	for (;;) {
		if (sync_readiness(q) < 0) {
			return -1;
		}
		if (IODataQueueDataAvailable(q->memory)) {
			return 1;
		}
		tp = NULL;
		if (timeout_ns >= 0) {
			if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) {
				return -1;
			}
			int64_t elapsed = (int64_t)(now.tv_sec - started.tv_sec) * 1000000000 +
			    now.tv_nsec - started.tv_nsec;
			if (elapsed >= timeout_ns) {
				return 0;
			}
			int64_t remaining = timeout_ns - elapsed;
			ts.tv_sec = remaining / 1000000000;
			ts.tv_nsec = remaining % 1000000000;
			tp = &ts;
		}
		int n = kevent(q->kq, NULL, 0, &ev, 1, tp);
		if (n < 0) {
			return -1;
		}
		if (n > 0 && (ev.flags & EV_ERROR)) {
			errno = ev.data != 0 ? (int)ev.data : EIO;
			return -1;
		}
		if (IODataQueueDataAvailable(q->memory)) {
			return 1;
		}
		if (n == 0) {
			return 0;
		}
	}
}
