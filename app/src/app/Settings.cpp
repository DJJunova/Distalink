#include "app/Settings.h"

#include "util/Files.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace psr {

namespace {

constexpr size_t kMaxProfileNameLength = 60;
constexpr size_t kMaxUiValueBytes = 6u * 1024u * 1024u; // a background image as a data URL fits

std::string Localised(const json &value, const std::string &language)
{
	if(value.is_string())
		return value.get<std::string>();
	if(value.is_object())
	{
		std::string text = JsonString(value, language);
		if(text.empty())
			text = JsonString(value, "fr");
		if(text.empty())
			text = JsonString(value, "en");
		return text;
	}
	return {};
}

} // namespace

bool Settings::Load(const std::filesystem::path &schemaFile, const std::filesystem::path &configFile, std::string &error)
{
	configFile_ = configFile;
	defs_.clear();
	index_.clear();
	profiles_.clear();
	values_ = json::object();
	ui_ = json::object();

	std::string text;
	if(!ReadFileText(schemaFile, text))
	{
		error = "Cannot read " + Narrow(schemaFile.wstring());
		return false;
	}
	json schema = json::parse(text, nullptr, false);
	if(schema.is_discarded() || !schema.contains("sections"))
	{
		error = "Invalid settings schema: " + Narrow(schemaFile.wstring());
		return false;
	}

	for(const auto &section : schema["sections"])
	{
		if(!section.contains("groups"))
			continue;
		for(const auto &group : section["groups"])
		{
			if(!group.contains("items"))
				continue;
			for(const auto &item : group["items"])
			{
				SettingDef def;
				def.key = JsonString(item, "key");
				def.type = JsonString(item, "type");
				if(def.key.empty() || def.type.empty())
					continue;
				def.profileScope = JsonString(item, "scope") == "profile";
				def.fallback = item.contains("default") ? item["default"] : json();
				if(item.contains("min") && item.contains("max"))
				{
					def.hasRange = true;
					def.min = JsonValue<double>(item, "min", 0.0);
					def.max = JsonValue<double>(item, "max", 0.0);
				}
				def.minNonZero = JsonValue<double>(item, "minNonZero", 0.0);
				if(item.contains("options") && item["options"].is_array())
				{
					for(const auto &option : item["options"])
					{
						if(option.contains("value"))
							def.options.push_back(option["value"]);
					}
				}
				if(def.type == "keymap" && def.fallback.is_object())
				{
					for(auto it = def.fallback.begin(); it != def.fallback.end(); ++it)
						def.mapKeys.push_back(it.key());
					if(item.contains("codes") && item["codes"].is_array())
					{
						for(const auto &code : item["codes"])
						{
							if(code.is_string())
								def.mapValues.push_back(code.get<std::string>());
						}
					}
				}
				else if(def.type == "padmap")
				{
					for(const char *list : { "sources", "targets" })
					{
						if(!item.contains(list) || !item[list].is_array())
							continue;
						auto &names = list == std::string_view("sources") ? def.mapKeys : def.mapValues;
						for(const auto &name : item[list])
						{
							if(name.is_string())
								names.push_back(name.get<std::string>());
						}
					}
				}
				index_[def.key] = defs_.size();
				defs_.push_back(std::move(def));
			}
		}
	}

	if(schema.contains("builtinProfiles") && schema["builtinProfiles"].is_array())
	{
		for(const auto &entry : schema["builtinProfiles"])
		{
			StreamProfile profile;
			profile.id = JsonString(entry, "id");
			if(profile.id.empty())
				continue;
			profile.builtin = true;
			profile.experimental = JsonValue<bool>(entry, "experimental", false);
			profile.nameByLanguage = entry.contains("name") ? entry["name"] : json();
			if(entry.contains("values") && entry["values"].is_object())
				profile.values = entry["values"];
			profile.factoryValues = profile.values;
			profiles_.push_back(std::move(profile));
		}
	}
	if(profiles_.empty())
	{
		error = "The settings schema declares no stream profile.";
		return false;
	}

	std::string configText;
	switch(ReadFileTextChecked(configFile_, configText))
	{
		case FileRead::Missing:
			firstRun_ = true;
			needsInitialWrite_ = true;
			return true;
		case FileRead::Failed:
			// It is there and cannot be read (another program holds it, a disk error):
			// not a first run, and nothing is written over it. Defaults for this run.
			LogError("settings", "settings.json exists but cannot be read; defaults are used and nothing is saved this time");
			readFailed_ = true;
			return true;
		case FileRead::Ok:
			break;
	}
	json config = json::parse(configText, nullptr, false);
	if(config.is_discarded() || !config.is_object())
	{
		// Keep the unreadable file aside rather than silently overwriting it.
		std::error_code ec;
		std::filesystem::path broken = configFile_;
		broken += L".broken";
		std::filesystem::rename(configFile_, broken, ec);
		if(ec)
		{
			// Not set aside: then it is not written over either (it may still be
			// repaired by hand). Defaults for this run.
			LogError("settings", "settings.json is unreadable and could not be set aside ({}); defaults are used and nothing is saved this time",
					ec.message());
			readFailed_ = true;
			return true;
		}
		LogWarn("settings", "settings.json was unreadable and has been set aside; defaults are used");
		firstRun_ = true;
		needsInitialWrite_ = true;
		return true;
	}

	if(config.contains("values") && config["values"].is_object())
	{
		for(auto it = config["values"].begin(); it != config["values"].end(); ++it)
		{
			const SettingDef *def = Find(it.key());
			if(!def || def->profileScope)
				continue;
			json normalised;
			std::string ignored;
			if(Normalize(*def, it.value(), normalised, ignored))
				values_[it.key()] = std::move(normalised);
		}
		// "display.pacing" (up to 0.7.4) is "display.smoothness" now. The two pacings that held
		// the pictures for the sake of the motion carry over. The one made for the shortest delay
		// does not: every picture now goes as soon as it can without the small stutters it left,
		// which is what the new default does.
		const std::string pacing = JsonString(config["values"], "display.pacing");
		if((pacing == "smooth" || pacing == "balanced") && !config["values"].contains("display.smoothness") && Find("display.smoothness"))
			values_["display.smoothness"] = "smooth";
	}
	if(config.contains("ui") && config["ui"].is_object())
		ui_ = config["ui"];
	// What the user changed in the built-in profiles: { id: { key: value } }.
	if(config.contains("builtinProfiles") && config["builtinProfiles"].is_object())
	{
		for(auto &profile : profiles_)
		{
			const auto changed = config["builtinProfiles"].find(profile.id);
			if(!profile.builtin || changed == config["builtinProfiles"].end() || !changed->is_object())
				continue;
			for(auto it = changed->begin(); it != changed->end(); ++it)
			{
				const SettingDef *def = Find(it.key());
				if(!def || !def->profileScope)
					continue;
				json normalised;
				std::string ignored;
				if(Normalize(*def, it.value(), normalised, ignored))
					profile.values[it.key()] = std::move(normalised);
			}
		}
	}
	if(config.contains("profiles") && config["profiles"].is_array())
	{
		for(const auto &entry : config["profiles"])
		{
			StreamProfile profile;
			profile.id = JsonString(entry, "id");
			profile.name = JsonString(entry, "name");
			if(profile.id.empty() || profile.name.empty() || FindProfile(profile.id))
				continue;
			if(entry.contains("values") && entry["values"].is_object())
			{
				for(auto it = entry["values"].begin(); it != entry["values"].end(); ++it)
				{
					const SettingDef *def = Find(it.key());
					if(!def || !def->profileScope)
						continue;
					json normalised;
					std::string ignored;
					if(Normalize(*def, it.value(), normalised, ignored))
						profile.values[it.key()] = std::move(normalised);
				}
			}
			profiles_.push_back(std::move(profile));
		}
	}
	return true;
}

const SettingDef *Settings::Find(std::string_view key) const
{
	auto it = index_.find(std::string(key));
	return it == index_.end() ? nullptr : &defs_[it->second];
}

bool Settings::Normalize(const SettingDef &def, const json &value, json &out, std::string &error) const
{
	if(def.type == "bool")
	{
		if(!value.is_boolean())
		{
			error = "expected true or false";
			return false;
		}
		out = value;
		return true;
	}
	if(def.type == "enum")
	{
		for(const auto &option : def.options)
		{
			if(option == value)
			{
				out = option;
				return true;
			}
			// The interface may send "60" for 60: compare numerically too.
			if(option.is_number() && value.is_number() && option.get<double>() == value.get<double>())
			{
				out = option;
				return true;
			}
			// And the other way round: an option written as text that reads as a
			// number ("10" bits) may arrive as the number.
			if(option.is_string() && value.is_number() && option.get<std::string>() == value.dump())
			{
				out = option;
				return true;
			}
		}
		error = "value is not one of the allowed options";
		return false;
	}
	if(def.type == "int" || def.type == "float")
	{
		if(!value.is_number())
		{
			error = "expected a number";
			return false;
		}
		double number = value.get<double>();
		if(!std::isfinite(number))
		{
			error = "expected a finite number";
			return false;
		}
		if(def.hasRange)
			number = std::clamp(number, def.min, def.max);
		if(def.minNonZero > 0.0 && number > 0.0 && number < def.minNonZero)
			number = def.minNonZero;
		if(def.type == "int")
			out = static_cast<int64_t>(std::llround(number));
		else
			out = number;
		return true;
	}
	if(def.type == "keymap" || def.type == "padmap")
	{
		// { name: text }. A key map is always complete (a name left out takes its
		// default, "" means "no key"); a button map only lists what was changed.
		if(!value.is_object())
		{
			error = "expected an object";
			return false;
		}
		const bool keymap = def.type == "keymap";
		json clean = json::object();
		for(const auto &name : def.mapKeys)
		{
			const auto it = value.find(name);
			if(it == value.end())
			{
				if(keymap)
					clean[name] = JsonString(def.fallback, name);
				continue;
			}
			if(!it->is_string())
			{
				error = name + ": expected text";
				return false;
			}
			const std::string text = it->get<std::string>();
			const bool plain = text.size() <= 32
					&& std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
			const bool listed = def.mapValues.empty() || std::find(def.mapValues.begin(), def.mapValues.end(), text) != def.mapValues.end();
			// (an empty text in a key map: this part of the controller has no key)
			if(!plain || !(listed || (keymap && text.empty())))
			{
				error = name + ": value not allowed";
				return false;
			}
			if(!keymap && (text.empty() || text == name))
				continue; // a button sending itself is simply not remapped
			clean[name] = text;
		}
		out = std::move(clean);
		return true;
	}
	// device, path, hotkey, profile and anything textual
	if(!value.is_string())
	{
		error = "expected text";
		return false;
	}
	std::string text = value.get<std::string>();
	if(text.size() > 1024)
	{
		error = "text is too long";
		return false;
	}
	out = std::move(text);
	return true;
}

json Settings::Get(std::string_view key) const
{
	auto it = values_.find(key);
	if(it != values_.end())
		return *it;
	const SettingDef *def = Find(key);
	return def ? def->fallback : json();
}

bool Settings::GetBool(std::string_view key) const
{
	json value = Get(key);
	return value.is_boolean() ? value.get<bool>() : false;
}

int Settings::GetInt(std::string_view key) const
{
	json value = Get(key);
	return value.is_number() ? static_cast<int>(std::llround(value.get<double>())) : 0;
}

double Settings::GetDouble(std::string_view key) const
{
	json value = Get(key);
	return value.is_number() ? value.get<double>() : 0.0;
}

std::string Settings::GetString(std::string_view key) const
{
	json value = Get(key);
	if(value.is_string())
		return value.get<std::string>();
	if(value.is_number_integer())
		return std::to_string(value.get<int64_t>());
	return {};
}

bool Settings::Set(const std::string &key, const json &value, std::string &error)
{
	const SettingDef *def = Find(key);
	if(!def)
	{
		error = "unknown setting: " + key;
		return false;
	}
	if(def->profileScope)
	{
		error = key + " belongs to a stream profile";
		return false;
	}
	json normalised;
	if(!Normalize(*def, value, normalised, error))
		return false;
	if(Get(key) == normalised)
		return true;
	values_[key] = std::move(normalised);
	dirty_ = true;
	return true;
}

void Settings::Reset(const std::string &key)
{
	if(key.empty())
	{
		values_ = json::object();
		// The stream settings shown with the others are those of the built-in
		// profiles: they go back to their own values too. Custom profiles are kept.
		for(auto &profile : profiles_)
		{
			if(profile.builtin)
				profile.values = profile.factoryValues;
		}
	}
	else
		values_.erase(key);
	dirty_ = true;
}

json Settings::GlobalJson() const
{
	json result = json::object();
	for(const auto &def : defs_)
	{
		if(!def.profileScope)
			result[def.key] = Get(def.key);
	}
	return result;
}

void Settings::SetUi(const std::string &key, const json &value)
{
	if(key.empty() || key.size() > 200)
		return;
	if(value.is_null())
		ui_.erase(key);
	else
	{
		if(JsonDump(value).size() > kMaxUiValueBytes)
		{
			LogWarn("settings", "Interface value '{}' is too large and was not stored", key);
			return;
		}
		ui_[key] = value;
	}
	dirty_ = true;
}

const StreamProfile *Settings::FindProfile(std::string_view id) const
{
	for(const auto &profile : profiles_)
	{
		if(profile.id == id)
			return &profile;
	}
	return nullptr;
}

const StreamProfile &Settings::DefaultProfile() const
{
	// (a profile deleted since, or a file edited by hand: the schema's own choice)
	if(const StreamProfile *chosen = FindProfile(GetString("session.defaultProfile")))
		return *chosen;
	if(const SettingDef *def = Find("session.defaultProfile"); def && def->fallback.is_string())
	{
		if(const StreamProfile *usual = FindProfile(def->fallback.get<std::string>()))
			return *usual;
	}
	return profiles_.front();
}

bool Settings::ProfileModified(const StreamProfile &profile) const
{
	if(!profile.builtin)
		return false;
	for(const auto &def : defs_)
	{
		if(!def.profileScope)
			continue;
		const auto factory = profile.factoryValues.find(def.key);
		if(ProfileValue(profile, def.key) != (factory != profile.factoryValues.end() ? *factory : def.fallback))
			return true;
	}
	return false;
}

json Settings::ProfileValue(const StreamProfile &profile, std::string_view key) const
{
	auto it = profile.values.find(key);
	if(it != profile.values.end())
		return *it;
	const SettingDef *def = Find(key);
	return def ? def->fallback : json();
}

std::string Settings::ProfileName(const StreamProfile &profile, const std::string &language) const
{
	return profile.builtin ? Localised(profile.nameByLanguage, language) : profile.name;
}

std::string Settings::ProfileSummary(const StreamProfile &profile, const std::string &language) const
{
	const bool french = language != "en";
	const json resolution = ProfileValue(profile, "video.resolution");
	const json fps = ProfileValue(profile, "video.fps");
	const json codec = ProfileValue(profile, "video.codec");
	const json bitrate = ProfileValue(profile, "video.bitrate");

	std::string codecText = "H.264";
	if(codec == "hevc")
		codecText = "HEVC";
	else if(codec == "hevc_hdr")
		codecText = "HEVC HDR";

	std::string bitrateText;
	const int kbps = bitrate.is_number() ? static_cast<int>(bitrate.get<double>()) : 0;
	if(kbps <= 0)
		bitrateText = french ? "débit auto" : "auto bitrate";
	else if(kbps % 1000 == 0)
		bitrateText = std::format("{} Mb/s", kbps / 1000);
	else
		bitrateText = std::format("{:.1f} Mb/s", kbps / 1000.0);

	return std::format("{}p · {} {} · {} · {}", resolution.is_number() ? static_cast<int>(resolution.get<double>()) : 0,
			fps.is_number() ? static_cast<int>(fps.get<double>()) : 0, french ? "i/s" : "fps", codecText, bitrateText);
}

json Settings::ProfilesJson(const std::string &language) const
{
	json result = json::array();
	const StreamProfile &usual = DefaultProfile();
	for(const auto &profile : profiles_)
	{
		json values = json::object();
		for(const auto &def : defs_)
		{
			if(def.profileScope)
				values[def.key] = ProfileValue(profile, def.key);
		}
		result.push_back({ { "id", profile.id },
				{ "name", ProfileName(profile, language) },
				{ "builtin", profile.builtin },
				{ "summary", ProfileSummary(profile, language) },
				{ "experimental", profile.experimental },
				{ "default", &profile == &usual },
				{ "modified", ProfileModified(profile) },
				{ "values", std::move(values) } });
	}
	return result;
}

std::string Settings::SaveProfile(const json &input, std::string &error)
{
	const std::string id = JsonString(input, "id");
	const StreamProfile *existing = id.empty() ? nullptr : FindProfile(id);
	// A built-in profile keeps its name (it follows the language): only its values change.
	const bool keepsName = existing && existing->builtin;

	std::string name = Trim(JsonString(input, "name"));
	if(name.empty() && !keepsName)
	{
		error = "profile name is empty";
		return {};
	}
	// (in characters: cutting bytes could leave half a letter at the end)
	name = Trim(TruncateUtf8(name, kMaxProfileNameLength));

	json values = json::object();
	if(input.contains("values") && input["values"].is_object())
	{
		for(auto it = input["values"].begin(); it != input["values"].end(); ++it)
		{
			const SettingDef *def = Find(it.key());
			if(!def || !def->profileScope)
				continue;
			json normalised;
			std::string reason;
			if(!Normalize(*def, it.value(), normalised, reason))
			{
				error = it.key() + ": " + reason;
				return {};
			}
			values[it.key()] = std::move(normalised);
		}
	}

	for(auto &profile : profiles_)
	{
		if(profile.id == id && !id.empty())
		{
			if(!profile.builtin)
				profile.name = name;
			for(auto it = values.begin(); it != values.end(); ++it)
				profile.values[it.key()] = it.value();
			dirty_ = true;
			return profile.id;
		}
	}

	// New profile.
	StreamProfile created;
	for(int number = 1;; number++)
	{
		created.id = std::format("custom-{}", number);
		if(!FindProfile(created.id))
			break;
	}
	created.name = name;
	for(auto it = values.begin(); it != values.end(); ++it)
		created.values[it.key()] = it.value();
	profiles_.push_back(created);
	dirty_ = true;
	return created.id;
}

std::string Settings::DuplicateProfile(const std::string &id, const std::string &language)
{
	const StreamProfile *source = FindProfile(id);
	if(!source)
		return {};
	// No id: SaveProfile then always creates a new custom profile.
	json copy = { { "name", ProfileName(*source, language) + (language == "en" ? " (copy)" : " (copie)") },
		{ "values", source->values } };
	std::string error;
	return SaveProfile(copy, error);
}

bool Settings::DeleteProfile(const std::string &id)
{
	auto it = std::find_if(profiles_.begin(), profiles_.end(), [&](const StreamProfile &profile) { return profile.id == id; });
	if(it == profiles_.end() || it->builtin)
		return false;
	// No setting may keep naming a profile that no longer exists (the default one,
	// the one for play away from home): a profile created later could take the
	// same id and be chosen without anyone having asked.
	for(const auto &def : defs_)
	{
		if(def.type == "profile" && !def.profileScope && GetString(def.key) == id)
			values_.erase(def.key);
	}
	profiles_.erase(it);
	dirty_ = true;
	return true;
}

bool Settings::ResetProfile(const std::string &id)
{
	for(auto &profile : profiles_)
	{
		if(profile.id != id)
			continue;
		if(!profile.builtin)
			return false;
		profile.values = profile.factoryValues;
		dirty_ = true;
		return true;
	}
	return false;
}

void Settings::Flush(bool force)
{
	if(readFailed_ || (!dirty_ && !needsInitialWrite_))
		return;
	// A file another program holds for a while is not retried every second (each
	// failure writes an error to the log): the last write before closing always is.
	if(!force && retryAtMs_ != 0 && SteadyMs() < retryAtMs_)
		return;
	json profiles = json::array();
	// Built-in profiles: only what differs from the schema is written, so a later
	// version of the application can still improve the values left alone.
	json builtin = json::object();
	for(const auto &profile : profiles_)
	{
		if(!profile.builtin)
		{
			profiles.push_back({ { "id", profile.id }, { "name", profile.name }, { "values", profile.values } });
			continue;
		}
		json changed = json::object();
		for(const auto &def : defs_)
		{
			if(!def.profileScope)
				continue;
			const json value = ProfileValue(profile, def.key);
			const auto factory = profile.factoryValues.find(def.key);
			if(value != (factory != profile.factoryValues.end() ? *factory : def.fallback))
				changed[def.key] = value;
		}
		if(!changed.empty())
			builtin[profile.id] = std::move(changed);
	}
	json document = { { "version", 1 },
		{ "values", values_ },
		{ "ui", ui_ },
		{ "profiles", std::move(profiles) },
		{ "builtinProfiles", std::move(builtin) } };
	if(WriteFileAtomic(configFile_, document.dump(2, ' ', false, json::error_handler_t::replace)))
	{
		dirty_ = false;
		needsInitialWrite_ = false;
		retryAtMs_ = 0;
		failedWrites_ = 0;
	}
	else
	{
		failedWrites_ = std::min(failedWrites_ + 1, 6);
		retryAtMs_ = SteadyMs() + (1000LL << failedWrites_);
	}
}

} // namespace psr
