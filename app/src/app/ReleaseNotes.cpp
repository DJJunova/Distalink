#include "app/ReleaseNotes.h"

#include "app/MainThread.h"
#include "util/Files.h"
#include "util/Https.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <windows.h>

#include <format>
#include <thread>
#include <utility>

namespace psr {

namespace {

constexpr const char *kReleasesUrl = "https://api.github.com/repos/DJJunova/Distalink/releases?per_page=100";
constexpr int64_t kFreshMs = 10 * 60 * 1000;

} // namespace

ReleaseNotes::ReleaseNotes() : cancel_(std::make_shared<std::atomic<bool>>(false))
{
}

ReleaseNotes::~ReleaseNotes()
{
	Stop();
}

std::filesystem::path ReleaseNotes::File() const
{
	return Paths::LocalDir() / L"release-notes.json";
}

void ReleaseNotes::Init()
{
	std::string text;
	if(!ReadFileText(File(), text))
		return;
	const json kept = json::parse(text, nullptr, false);
	if(!kept.is_object() || !kept.contains("releases") || !kept["releases"].is_array())
		return;
	releases_ = kept["releases"];
	fetchedAtMs_ = JsonValue<int64_t>(kept, "fetchedAt", 0);
}

void ReleaseNotes::Stop()
{
	cancel_->store(true);
	waiting_.clear();
}

bool ReleaseNotes::Fresh() const
{
	// (a clock set back since then: not fresh)
	const int64_t age = EpochMs() - fetchedAtMs_;
	return fetchedAtMs_ != 0 && age >= 0 && age < kFreshMs;
}

void ReleaseNotes::Fetch(std::function<void(bool)> done)
{
	if(cancel_->load())
		return;
	if(done)
		waiting_.push_back(std::move(done));
	if(running_)
		return;
	running_ = true;
	const std::shared_ptr<std::atomic<bool>> cancel = cancel_;
	std::thread([this, cancel] {
		SetThreadDescription(GetCurrentThread(), L"Distalink release notes");
		HttpsRequest request;
		request.url = kReleasesUrl;
		request.headers = { { "Accept", "application/vnd.github+json" }, { "X-GitHub-Api-Version", "2022-11-28" },
			{ "User-Agent", std::string("Distalink/") + PSR_VERSION } };
		request.timeoutMs = 15000;
		request.cancel = cancel.get();
		const HttpsResponse answer = HttpsSend(request);
		std::string error = answer.error;
		json releases;
		if(error.empty() && answer.status != 200)
			error = std::format("HTTP {}", answer.status);
		if(error.empty())
		{
			releases = Parse(answer.body);
			if(releases.is_null())
				error = "unreadable answer";
		}
		if(cancel->load())
			return;
		MainThread::Post([this, cancel, error = std::move(error), releases = std::move(releases)]() mutable {
			if(cancel->load())
				return;
			running_ = false;
			if(error.empty())
			{
				releases_ = std::move(releases);
				fetchedAtMs_ = EpochMs();
				LogInfo("update", "Patch notes of {} versions received", releases_.size());
				if(!WriteFileAtomic(File(), JsonDump(ToJson())))
					LogWarn("update", "The patch notes could not be kept for later");
			}
			else
				LogWarn("update", "The patch notes could not be fetched: {}", error);
			for(const auto &waiter : std::exchange(waiting_, {}))
				waiter(error.empty());
		});
	}).detach();
}

json ReleaseNotes::ToJson() const
{
	return { { "releases", releases_ }, { "fetchedAt", fetchedAtMs_ } };
}

json ReleaseNotes::Parse(const std::string &body)
{
	const json list = json::parse(body, nullptr, false);
	if(!list.is_array())
		return nullptr;
	json out = json::array();
	for(const json &release : list)
	{
		if(JsonValue<bool>(release, "draft", false) || JsonValue<bool>(release, "prerelease", false))
			continue;
		std::string version = JsonString(release, "tag_name");
		if(!version.empty() && (version[0] == 'v' || version[0] == 'V'))
			version.erase(0, 1);
		if(version.empty())
			continue;
		out.push_back({ { "version", version }, { "name", JsonString(release, "name") },
			{ "publishedAt", JsonString(release, "published_at") }, { "url", JsonString(release, "html_url") },
			{ "notes", JsonString(release, "body") } });
	}
	return out;
}

} // namespace psr
