#include "async_io_native.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>

enum { k_oh2_async_max_payload = 64 };

struct oh2_async_slot
{
	bool in_use;
	bool running;
	bool cancelled;
	long id;
	int priority;
	int category;
	uint64_t seq;
	oh2_async_callback_fn callback;
	uint8_t payload[k_oh2_async_max_payload];
	uint32_t payload_size;
	bool volatile *done_flag;
};

static INIT_ONCE g_async_init_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_async_cs;
static CONDITION_VARIABLE g_async_work_cv;
static CONDITION_VARIABLE g_async_done_cv;
static HANDLE g_async_thread = NULL;
static bool g_async_running = false;
static bool g_async_stopping = false;
static long g_async_next_id = 1; /* preserved across restarts so retired IDs never collide */
static uint64_t g_async_next_seq = 1;
static oh2_async_slot g_async_slots[k_oh2_async_queue_capacity];

static BOOL CALLBACK init_async_sync_cb(PINIT_ONCE, PVOID, PVOID *)
{
	InitializeCriticalSection(&g_async_cs);
	InitializeConditionVariable(&g_async_work_cv);
	InitializeConditionVariable(&g_async_done_cv);
	return TRUE;
}

static void ensure_sync(void)
{
	InitOnceExecuteOnce(&g_async_init_once, init_async_sync_cb, NULL, NULL);
}

static int find_best_slot_locked(void)
{
	int best = -1;
	for (int i = 0; i < k_oh2_async_queue_capacity; i++)
	{
		oh2_async_slot const &s = g_async_slots[i];
		if (!s.in_use) continue;
		if (best < 0 ||
			s.priority > g_async_slots[best].priority ||
			(s.priority == g_async_slots[best].priority && s.seq < g_async_slots[best].seq))
		{
			best = i;
		}
	}
	return best;
}

static int count_pending_locked(void)
{
	int n = 0;
	for (int i = 0; i < k_oh2_async_queue_capacity; i++)
	{
		if (g_async_slots[i].in_use) n++;
	}
	return n;
}

static DWORD WINAPI async_worker_proc(LPVOID)
{
	for (;;)
	{
		EnterCriticalSection(&g_async_cs);
		int idx = -1;
		for (;;)
		{
			idx = find_best_slot_locked();
			if (idx >= 0) break;
			if (g_async_stopping)
			{
				LeaveCriticalSection(&g_async_cs);
				return 0;
			}
			SleepConditionVariableCS(&g_async_work_cv, &g_async_cs, INFINITE);
		}

		/* Copy task payload privately before releasing lock so producer updates never race */
		oh2_async_slot &slot = g_async_slots[idx];
		slot.running = true;
		long task_id = slot.id;
		oh2_async_callback_fn cb = slot.callback;
		uint8_t local_payload[k_oh2_async_max_payload];
		uint32_t psz = slot.payload_size;
		if (psz > 0) memcpy(local_payload, slot.payload, psz);
		bool cancelled_before = slot.cancelled;
		LeaveCriticalSection(&g_async_cs);

		oh2_async_result res = OH2_ASYNC_DONE;
		if (!cancelled_before && cb)
		{
			res = cb(psz > 0 ? (void *)local_payload : NULL);
		}

		EnterCriticalSection(&g_async_cs);
		if (slot.in_use && slot.id == task_id)
		{
			slot.running = false;
			if (res == OH2_ASYNC_RETRY && !slot.cancelled)
			{
				if (psz > 0) memcpy(slot.payload, local_payload, psz);
				WakeConditionVariable(&g_async_work_cv);
			}
			else
			{
				bool volatile *df = slot.done_flag;
				slot.in_use = false;
				slot.cancelled = false;
				slot.done_flag = NULL;
				if (df) *df = true;
				WakeAllConditionVariable(&g_async_done_cv);
			}
		}
		LeaveCriticalSection(&g_async_cs);
	}
}

bool oh2_async_io_start(void)
{
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	if (g_async_running)
	{
		LeaveCriticalSection(&g_async_cs);
		return true;
	}
	memset(g_async_slots, 0, sizeof(g_async_slots));
	g_async_stopping = false;
	g_async_thread = CreateThread(NULL, 0, async_worker_proc, NULL, 0, NULL);
	g_async_running = (g_async_thread != NULL);
	bool ok = g_async_running;
	LeaveCriticalSection(&g_async_cs);
	return ok;
}

void oh2_async_io_stop(void)
{
	ensure_sync();
	HANDLE th = NULL;
	EnterCriticalSection(&g_async_cs);
	if (!g_async_running)
	{
		LeaveCriticalSection(&g_async_cs);
		return;
	}
	g_async_stopping = true;
	th = g_async_thread;
	g_async_thread = NULL;
	g_async_running = false;
	WakeAllConditionVariable(&g_async_work_cv);
	LeaveCriticalSection(&g_async_cs);

	if (th)
	{
		WaitForSingleObject(th, INFINITE);
		CloseHandle(th);
	}

	EnterCriticalSection(&g_async_cs);
	/* Clear slot pointers while preserving monotonic g_async_next_id across restarts */
	memset(g_async_slots, 0, sizeof(g_async_slots));
	g_async_stopping = false;
	WakeAllConditionVariable(&g_async_done_cv);
	LeaveCriticalSection(&g_async_cs);
}

bool oh2_async_io_is_running(void)
{
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	bool r = g_async_running;
	LeaveCriticalSection(&g_async_cs);
	return r;
}

long oh2_async_io_submit(
	int priority,
	int category,
	oh2_async_callback_fn callback,
	void const *payload,
	uint32_t payload_size,
	bool volatile *done_flag)
{
	if (!callback || payload_size > k_oh2_async_max_payload)
		return -1;
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	if (!g_async_running || g_async_stopping)
	{
		LeaveCriticalSection(&g_async_cs);
		return -1;
	}
	int free_idx = -1;
	for (int i = 0; i < k_oh2_async_queue_capacity; i++)
	{
		if (!g_async_slots[i].in_use) { free_idx = i; break; }
	}
	if (free_idx < 0)
	{
		LeaveCriticalSection(&g_async_cs);
		return -1;
	}
	long id = g_async_next_id++;
	if (g_async_next_id <= 0) g_async_next_id = 1;
	oh2_async_slot &s = g_async_slots[free_idx];
	memset(&s, 0, sizeof(s));
	s.in_use = true;
	s.id = id;
	s.priority = priority;
	s.category = category;
	s.seq = g_async_next_seq++;
	s.callback = callback;
	s.payload_size = payload_size;
	if (payload && payload_size > 0) memcpy(s.payload, payload, payload_size);
	s.done_flag = done_flag;
	if (done_flag) *done_flag = false;
	WakeConditionVariable(&g_async_work_cv);
	LeaveCriticalSection(&g_async_cs);
	return id;
}

bool oh2_async_io_reprioritize(long task_id, int new_priority)
{
	if (task_id <= 0) return false;
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	bool found = false;
	for (int i = 0; i < k_oh2_async_queue_capacity; i++)
	{
		if (g_async_slots[i].in_use && g_async_slots[i].id == task_id)
		{
			g_async_slots[i].priority = new_priority;
			found = true;
			WakeConditionVariable(&g_async_work_cv);
			break;
		}
	}
	LeaveCriticalSection(&g_async_cs);
	return found;
}

bool oh2_async_io_cancel(long task_id)
{
	if (task_id <= 0) return false;
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	bool found = false;
	for (int i = 0; i < k_oh2_async_queue_capacity; i++)
	{
		oh2_async_slot &s = g_async_slots[i];
		if (s.in_use && s.id == task_id)
		{
			found = true;
			if (s.running)
			{
				s.cancelled = true;
			}
			else
			{
				bool volatile *df = s.done_flag;
				s.in_use = false;
				s.done_flag = NULL;
				if (df) *df = true;
				WakeAllConditionVariable(&g_async_done_cv);
			}
			break;
		}
	}
	LeaveCriticalSection(&g_async_cs);
	return found;
}

void oh2_async_io_wait(bool volatile const *done_flag)
{
	if (!done_flag) return;
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	while (!(*done_flag) && g_async_running)
	{
		SleepConditionVariableCS(&g_async_done_cv, &g_async_cs, INFINITE);
	}
	LeaveCriticalSection(&g_async_cs);
}

void oh2_async_io_drain_category(int category)
{
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	for (;;)
	{
		bool any = false;
		for (int i = 0; i < k_oh2_async_queue_capacity; i++)
		{
			if (g_async_slots[i].in_use && g_async_slots[i].category == category)
			{
				any = true;
				break;
			}
		}
		if (!any || !g_async_running) break;
		SleepConditionVariableCS(&g_async_done_cv, &g_async_cs, INFINITE);
	}
	LeaveCriticalSection(&g_async_cs);
}

void oh2_async_io_drain_all(void)
{
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	while (count_pending_locked() > 0 && g_async_running)
	{
		SleepConditionVariableCS(&g_async_done_cv, &g_async_cs, INFINITE);
	}
	LeaveCriticalSection(&g_async_cs);
}

long oh2_async_io_pending_count(void)
{
	ensure_sync();
	EnterCriticalSection(&g_async_cs);
	long n = (long)count_pending_locked();
	LeaveCriticalSection(&g_async_cs);
	return n;
}

void port_async_drain_category(int category)
{
	oh2_async_io_drain_category(category);
}

bool port_async_test_flag(bool volatile const *flag)
{
	if (!flag) return true;
	MemoryBarrier();
	return (*flag) != false;
}
