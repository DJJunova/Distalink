#include "util/Worker.h"

#include "util/Log.h"

#include <windows.h>

#include <exception>

namespace psr {

Worker::Worker(std::wstring name, bool passing) : name_(std::move(name)), passing_(passing)
{
	thread_ = std::thread([this] { Run(); });
}

Worker::~Worker()
{
	Stop();
}

void Worker::Post(std::function<void()> task)
{
	{
		std::lock_guard lock(mutex_);
		if(stopping_)
			return;
		tasks_.push_back(std::move(task));
	}
	wake_.notify_one();
}

void Worker::Stop()
{
	{
		std::lock_guard lock(mutex_);
		if(stopping_ && !thread_.joinable())
			return;
		stopping_ = true;
		if(passing_)
			tasks_.clear();
	}
	wake_.notify_one();
	if(thread_.joinable())
		thread_.join();
}

void Worker::Run()
{
	SetThreadDescription(GetCurrentThread(), name_.c_str());
	for(;;)
	{
		std::function<void()> task;
		{
			std::unique_lock lock(mutex_);
			wake_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
			if(tasks_.empty())
				return;
			task = std::move(tasks_.front());
			tasks_.pop_front();
		}
		try
		{
			task();
		}
		catch(const std::exception &error)
		{
			LogError("worker", "A background task failed: {}", error.what());
		}
	}
}

} // namespace psr
