#pragma once

#include "util/Json.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace psr {

/// One option declared in ui/data/settings.schema.json.
struct SettingDef
{
	std::string key;
	std::string type; // enum, bool, int, float, device, path, hotkey, profile, keymap, padmap
	bool profileScope = false;
	json fallback;
	bool hasRange = false;
	double min = 0;
	double max = 0;
	/// When above 0: the smallest value other than 0 (0 being a choice of its
	/// own, such as "automatic"); anything in between becomes this value.
	double minNonZero = 0;
	std::vector<json> options;
	/// keymap, padmap: the value is an object { name: text }. Names it may hold,
	/// and for padmap the texts allowed (empty: any short text).
	std::vector<std::string> mapKeys;
	std::vector<std::string> mapValues;
};

struct StreamProfile
{
	std::string id;
	std::string name; // custom profiles
	json nameByLanguage; // built-in profiles: {"fr": ..., "en": ...}
	bool builtin = false;
	bool experimental = false;
	json values = json::object();
	/// Built-in profiles: the values of the schema, which `values` may have been
	/// changed from (the user can adjust a built-in profile and put it back).
	json factoryValues = json::object();
};

/// Every option of the application. The list of options, their types, ranges
/// and defaults come from the schema file shared with the interface, so both
/// sides always agree. Main thread only.
class Settings
{
public:
	bool Load(const std::filesystem::path &schemaFile, const std::filesystem::path &configFile, std::string &error);

	const SettingDef *Find(std::string_view key) const;

	// ---- global values
	json Get(std::string_view key) const;
	bool GetBool(std::string_view key) const;
	int GetInt(std::string_view key) const;
	double GetDouble(std::string_view key) const;
	std::string GetString(std::string_view key) const;
	/// Validates against the schema. On refusal returns false and explains in error.
	bool Set(const std::string &key, const json &value, std::string &error);
	/// key empty: every global option.
	void Reset(const std::string &key);
	json GlobalJson() const;

	// ---- values owned by the interface (appearance, layout): stored, never interpreted
	const json &UiJson() const { return ui_; }
	void SetUi(const std::string &key, const json &value);

	// ---- stream profiles
	const std::vector<StreamProfile> &Profiles() const { return profiles_; }
	const StreamProfile *FindProfile(std::string_view id) const;
	/// The profile of every console that has none of its own: the one chosen in
	/// "session.defaultProfile", else the first built-in one. Always exists once
	/// Load succeeded.
	const StreamProfile &DefaultProfile() const;
	/// A built-in profile whose values are no longer the ones of the schema.
	bool ProfileModified(const StreamProfile &profile) const;
	/// Value for a profile-scoped option, falling back to the schema default.
	json ProfileValue(const StreamProfile &profile, std::string_view key) const;
	std::string ProfileName(const StreamProfile &profile, const std::string &language) const;
	std::string ProfileSummary(const StreamProfile &profile, const std::string &language) const;
	json ProfilesJson(const std::string &language) const;
	/// Creates a custom profile (no id, or an unknown one) or updates the profile
	/// named by the id: name and values of a custom one, values only of a built-in
	/// one. Returns its id, or empty on refusal.
	std::string SaveProfile(const json &profile, std::string &error);
	std::string DuplicateProfile(const std::string &id, const std::string &language);
	bool DeleteProfile(const std::string &id);
	/// Puts a built-in profile back to the values of the schema.
	bool ResetProfile(const std::string &id);

	/// True for the whole session when no settings file existed at startup.
	bool FirstRun() const { return firstRun_; }
	/// The settings file is there and could not be read: this run uses the defaults
	/// and writes nothing over it.
	bool ReadFailed() const { return readFailed_; }
	void MarkDirty() { dirty_ = true; }
	/// Writes the file when something changed since the last call.
	/// force: also during the wait that follows a failed write (when closing).
	void Flush(bool force = false);

private:
	bool Normalize(const SettingDef &def, const json &value, json &out, std::string &error) const;

	std::filesystem::path configFile_;
	std::vector<SettingDef> defs_;
	std::unordered_map<std::string, size_t> index_;
	json values_ = json::object();
	json ui_ = json::object();
	std::vector<StreamProfile> profiles_;
	bool firstRun_ = false;
	bool readFailed_ = false;
	bool needsInitialWrite_ = false;
	bool dirty_ = false;
	/// After a failed write: when the next one is tried (SteadyMs), and how many
	/// failed in a row (the wait doubles, up to a minute).
	int64_t retryAtMs_ = 0;
	int failedWrites_ = 0;
};

} // namespace psr
