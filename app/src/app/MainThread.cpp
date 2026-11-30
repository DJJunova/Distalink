#include "app/MainThread.h"

#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

namespace psr::MainThread {

namespace {

std::mutex g_mutex;
std::vector<std::function<void()>> g_tasks;
HWND g_window = nullptr;
UINT g_message = 0;
DWORD g_threadId = 0;
std::atomic<bool> g_signalled{ false };

} // namespace

void Init(HWND window, UINT message)
{
	std::lock_guard lock(g_mutex);
	g_window = window;
	g_message = message;
	g_threadId = GetCurrentThreadId();
}

void Shutdown()
{
	std::lock_guard lock(g_mutex);
	g_window = nullptr;
	g_tasks.clear();
}

bool IsCurrent()
{
	return GetCurrentThreadId() == g_threadId;
}

void Post(std::function<void()> task)
{
	HWND window;
	{
		std::lock_guard lock(g_mutex);
		if(!g_window)
			return;
		g_tasks.push_back(std::move(task));
		window = g_window;
	}
	// One wake-up message is enough for any number of queued tasks.
	if(!g_signalled.exchange(true))
		PostMessageW(window, g_message, 0, 0);
}

void Drain()
{
	g_signalled.store(false);
	std::vector<std::function<void()>> tasks;
	{
		std::lock_guard lock(g_mutex);
		tasks.swap(g_tasks);
	}
	for(auto &task : tasks)
	{
		if(task)
			task();
	}
}

} // namespace psr::MainThread
