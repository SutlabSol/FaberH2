#ifndef __OPENH2_ASYNC_IO_NATIVE_H__
#define __OPENH2_ASYNC_IO_NATIVE_H__
#pragma once

#include <stdint.h>

/* Thread-safe 150-slot priority async I/O worker matching sep27's queue depth
 * (k_async_queue_element_count = 150), with private task copy execution outside
 * the queue lock, retry support, category draining, reprioritization, cancellation,
 * and monotonic task IDs that never collide across restarts.
 */

enum { k_oh2_async_queue_capacity = 150 };

enum oh2_async_result
{
	OH2_ASYNC_DONE = 0,
	OH2_ASYNC_RETRY = 1
};

typedef oh2_async_result (*oh2_async_callback_fn)(void *task_ctx);

bool oh2_async_io_start(void);
void oh2_async_io_stop(void);
bool oh2_async_io_is_running(void);

/* Returns monotonic task ID > 0, or -1 if queue is full or stopped. */
long oh2_async_io_submit(
	int priority,
	int category,
	oh2_async_callback_fn callback,
	void const *payload,
	uint32_t payload_size,
	bool volatile *done_flag);

bool oh2_async_io_reprioritize(long task_id, int new_priority);
bool oh2_async_io_cancel(long task_id);
void oh2_async_io_wait(bool volatile const *done_flag);
void oh2_async_io_drain_category(int category);
void oh2_async_io_drain_all(void);
long oh2_async_io_pending_count(void);

#endif // __OPENH2_ASYNC_IO_NATIVE_H__
