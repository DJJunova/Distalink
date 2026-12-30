#pragma once

#include "render/Backdrop.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace psr {

/// The pictures behind the interface, as files: the last one of each console, kept when a
/// stream ends, the user's own, and those that come with the interface. They never leave this
/// PC. Main thread, except Write.
class Scenes
{
public:
	/// folder: where the pictures are kept. comesWith: the folder of those of the interface.
	void Init(std::filesystem::path folder, std::filesystem::path comesWith);
	const std::filesystem::path &Folder() const { return folder_; }

	/// When the last picture of this console was kept (ms since 1970); 0: there is none.
	int64_t At(const std::string &consoleId) const;
	/// The same for the picture the user chose.
	int64_t OwnAt() const { return ownAt_; }

	/// The names of the files (inside Folder): the picture itself, and a small one for the lists.
	static std::string Name(const std::string &consoleId, bool small_);
	std::filesystem::path File(const std::string &consoleId) const { return folder_ / Name(consoleId, false); }
	std::filesystem::path OwnFile() const { return folder_ / "own.jpg"; }
	/// The picture a console without one of its own gets, always the same for it ("valley"...).
	static const char *Given(const std::string &consoleId);
	std::filesystem::path GivenFile(const std::string &consoleId) const;

	/// Writes the picture of a console and its small one. Any thread.
	static bool Write(const std::filesystem::path &folder, const std::string &consoleId, const StillPicture &picture);
	/// What is on the disk for this console, whatever was noted (a write that failed).
	void Reread(const std::string &consoleId);
	void Noted(const std::string &consoleId, int64_t atMs) { kept_[Name(consoleId, false)] = atMs; }
	void OwnNoted(int64_t atMs) { ownAt_ = atMs; }

	/// The small picture of a capture, made once and kept: its name, for this file as it is
	/// (another one of the same name, or changed since, has another), and where it is.
	static std::string CaptureName(const std::string &file, uint64_t size, int64_t writtenMs);
	std::filesystem::path Captures() const { return folder_ / "captures"; }
	/// Makes it. Any thread. false: the capture cannot be read.
	static bool WriteCapture(const std::filesystem::path &capture, const std::filesystem::path &to);
	/// Deletes those of captures that are no longer there. Any thread.
	static void SweepCaptures(const std::filesystem::path &folder, const std::vector<std::string> &names);

	void Remove(const std::string &consoleId);
	/// The pictures of every console (the user would rather have none kept).
	void RemoveKept();
	void RemoveOwn();

private:
	std::filesystem::path folder_;
	std::filesystem::path comesWith_;
	std::map<std::string, int64_t> kept_; // by name of file
	int64_t ownAt_ = 0;
};

} // namespace psr
