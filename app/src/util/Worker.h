#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace psr {

/// One background thread running tasks in the order they were posted. Used for
/// everything that may block (network calls, joining the protocol threads) so
/// the window never freezes.
class Worker
{
public:
	/// passing: what it is given can be done another time, and does not hold up its end.
	explicit Worker(std::wstring name, bool passing = false);
	~Worker();
	Worker(const Worker &) = delete;
	Worker &operator=(const Worker &) = delete;

	void Post(std::function<void()> task);
	/// Runs what is already queued (unless passing), then ends the thread. Later posts are dropped.
	void Stop();

private:
	void Run();

	std::wstring name_;
	const bool passing_;
	std::mutex mutex_;
	std::condition_variable wake_;
	std::deque<std::function<void()>> tasks_;
	bool stopping_ = false;
	std::thread thread_;
};

} // namespace psr
