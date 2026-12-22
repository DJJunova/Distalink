#pragma once

#include "util/Json.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace psr {

/// The patch notes: the text of every release published on GitHub, as it is there.
///
/// GitHub is their only source; the last answer is kept in a file next to the logs, so
/// that they read without a connection. Same rules as Updater: each request runs on a
/// thread of its own that is never waited for, and hands its result to the main thread
/// unless Stop came first. Main thread only, except the static functions.
class ReleaseNotes
{
public:
	ReleaseNotes();
	~ReleaseNotes();
	ReleaseNotes(const ReleaseNotes &) = delete;
	ReleaseNotes &operator=(const ReleaseNotes &) = delete;

	/// Reads the copy kept from the last time.
	void Init();
	/// Abandons the request in progress (shutdown): nothing more comes back.
	void Stop();

	/// Asks GitHub, then calls done with whether it answered (a request already running
	/// answers everyone who asked meanwhile).
	void Fetch(std::function<void(bool ok)> done = {});
	/// GitHub answered a few minutes ago: no need to ask again.
	bool Fresh() const;
	/// { releases, fetchedAt }: see ReleaseNotesResult in ui/js/contract.d.ts.
	json ToJson() const;

	/// GitHub's list of releases reduced to what the interface shows, newest first as
	/// GitHub gives them; drafts and pre-releases left out. Null when the answer is not
	/// such a list.
	static json Parse(const std::string &body);

private:
	std::filesystem::path File() const;

	std::shared_ptr<std::atomic<bool>> cancel_;
	std::vector<std::function<void(bool)>> waiting_;
	bool running_ = false;
	json releases_ = json::array();
	int64_t fetchedAtMs_ = 0;
};

} // namespace psr
