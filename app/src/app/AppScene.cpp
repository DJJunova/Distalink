// What is behind the interface: the last picture of each console, kept when its stream ends (or
// a picture the user chose), and the settings of the picture seen on it.
#include "app/App.h"

#include "app/MainThread.h"
#include "util/Paths.h"
#include "util/Picture.h"
#include "util/StartTrace.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <shobjidl.h>

#include <algorithm>
#include <cmath>

namespace psr {

namespace {

constexpr wchar_t kScenesHost[] = L"scenes.distalink.app";
/// What the home showed last ({ console, look }): shown again at once at the next start.
constexpr char kSceneShown[] = "host.scene";
/// The largest picture shown behind the interface: the user's own can be larger.
constexpr int kShownWidth = 2880;
constexpr int kShownHeight = 1620;
constexpr int kOwnWidth = 3840;
constexpr int kOwnHeight = 2160;
/// Pictures the preview takes after a change: a filter needs one, another technology is given
/// the time of its cost to be measured, and of settling.
constexpr int kPreviewTouch = 2;
constexpr int kPreviewMeasure = 80;
constexpr int64_t kPreviewTellMs = 1450;

BackdropLook ReadLook(const json &look)
{
	const auto number = [](const json &value) { return value.is_number() ? std::clamp(value.get<float>(), 0.0f, 1.0f) : 0.0f; };
	const auto edge = [&](const char *name) {
		BackdropLook::Edge out;
		const auto it = look.find(name);
		if(it != look.end() && it->is_array() && it->size() == 4)
			out = { number((*it)[0]), number((*it)[1]), number((*it)[2]), number((*it)[3]) };
		return out;
	};
	BackdropLook out;
	if(!look.is_object())
		return out;
	out.left = edge("left");
	out.right = edge("right");
	out.top = edge("top");
	out.bottom = edge("bottom");
	out.veil = std::clamp(JsonValue<float>(look, "veil", 0.0f), 0.0f, 1.0f);
	out.blur = std::clamp(JsonValue<float>(look, "blur", 0.0f), 0.0f, 1.0f);
	out.colour = std::clamp(JsonValue<float>(look, "colour", 1.0f), 0.0f, 1.0f);
	return out;
}

} // namespace

/// At the very start: the picture is on its way while the graphics driver loads, and is there
/// before the interface.
void App::InitScene()
{
	scenes_.Init(Paths::LocalDir() / L"scenes", Paths::UiDir() / L"assets" / L"scenes");
	renderer_.SetLastPicture([this](const std::string &of, std::shared_ptr<StillPicture> picture) {
		MainThread::Post([this, of, picture = std::move(picture)] { OnLastPicture(of, picture); });
	});
	input_.SetHomePressed([this] { renderer_.HoldPicture(); });
	if(options_.noUi)
		return;
	const json shown = JsonValue<json>(settings_.UiJson(), kSceneShown, json::object());
	sceneConsole_ = JsonString(shown, "console");
	renderer_.SetBackdropLook(ReadLook(JsonValue<json>(shown, "look", json::object())), 0);
	LoadScene(160);
}

/// Which picture that is, for a console: its last one when there is one and the user wants it.
App::ScenePicture App::SceneFor(const std::string &consoleId) const
{
	const std::string wanted = settings_.GetString("scene.background");
	// (while the screen is being shown to others, nothing of what was played)
	const bool shy = settings_.GetBool("system.streamerMode");
	if(wanted == "plain")
		return { "plain", {} };
	if(wanted == "own" && scenes_.OwnAt() != 0)
		return { "own:" + std::to_string(scenes_.OwnAt()), scenes_.OwnFile() };
	if(wanted == "last" && !shy && scenes_.At(consoleId) != 0)
		return { "kept:" + consoleId + ":" + std::to_string(scenes_.At(consoleId)), scenes_.File(consoleId) };
	return { std::string("given:") + Scenes::Given(consoleId), scenes_.GivenFile(consoleId) };
}

/// Has the picture of the console shown read and put behind the interface, unless it is there.
void App::LoadScene(int fadeMs)
{
	const ScenePicture picture = SceneFor(sceneConsole_);
	if(picture.key == sceneKey_)
		return;
	// (what a stream left without being kept: there for as long as this console is shown)
	if(sceneKey_ == "left:" + sceneConsole_ && picture.key.starts_with("given:") && settings_.GetString("scene.background") == "last"
			&& !settings_.GetBool("system.streamerMode"))
		return;
	sceneKey_ = picture.key;
	const uint64_t asked = ++sceneAsked_;
	if(picture.file.empty())
	{
		renderer_.SetBackdrop(nullptr, fadeMs);
		return;
	}
	sceneWorker_.Post([this, asked, fadeMs, file = picture.file, instead = scenes_.GivenFile(sceneConsole_)] {
		if(asked != sceneAsked_)
			return; // (another one is wanted already)
		auto read = LoadPicture(file, kShownWidth, kShownHeight);
		if(!read)
			read = LoadPicture(instead, kShownWidth, kShownHeight);
		if(asked != sceneAsked_)
			return;
		StartTrace("picture behind the interface read");
		renderer_.SetBackdrop(std::move(read), fadeMs);
	});
}

/// The address of a file of the scenes' folder, for the page.
std::string App::SceneUrl(const std::string &name) const
{
	return "https://" + Narrow(kScenesHost) + "/" + name;
}

json App::SceneJson(const std::string &consoleId) const
{
	if(const int64_t at = scenes_.At(consoleId); at != 0 && !settings_.GetBool("system.streamerMode"))
	{
		return { { "at", at },
			{ "small", SceneUrl(UrlEncode(Scenes::Name(consoleId, true)) + "?v=" + std::to_string(at)) } };
	}
	return { { "at", 0 }, { "small", std::string("assets/scenes/") + Scenes::Given(consoleId) + "-small.jpg" } };
}

/// A stream ended and left its last picture behind the interface (none: a black screen).
void App::OnLastPicture(const std::string &of, const std::shared_ptr<StillPicture> &picture)
{
	if(shuttingDown_)
		return;
	if(!picture || of.empty())
	{
		// (nothing is behind the interface any more: what was there before comes back)
		sceneKey_.clear();
		LoadScene(300);
		return;
	}
	sceneConsole_ = of;
	if(!settings_.GetBool("scene.keep"))
	{
		// (it stays on screen, and nowhere else, until another takes its place)
		sceneKey_ = "left:" + of;
		if(settings_.GetString("scene.background") != "last" || settings_.GetBool("system.streamerMode"))
			LoadScene(300);
		return;
	}
	const int64_t at = EpochMs();
	scenes_.Noted(of, at);
	sceneKey_ = "kept:" + of + ":" + std::to_string(at);
	++sceneAsked_;
	LoadScene(300); // (nothing to do when the last picture is what the user wants to see)
	sceneWorker_.Post([this, of, at, picture, folder = scenes_.Folder()] {
		const bool written = Scenes::Write(folder, of, *picture);
		MainThread::Post([this, of, at, written] {
			if(shuttingDown_)
				return;
			if(!written)
			{
				LogWarn("app", "The last picture of the console could not be kept");
				if(scenes_.At(of) == at)
					scenes_.Reread(of); // (the one before is still there)
			}
			PushState({ "consoles" });
		});
	});
}

/// The settings of what is behind the interface changed.
void App::OnSceneSetting(const std::string &key)
{
	if(key == "scene.keep" && !settings_.GetBool("scene.keep"))
	{
		// (whoever does not want them kept does not want those of before either)
		sceneWorker_.Post([this] {
			MainThread::Post([this] {
				if(shuttingDown_ || settings_.GetBool("scene.keep"))
					return;
				scenes_.RemoveKept();
				LoadScene(300);
				PushState({ "consoles" });
			});
		});
		return;
	}
	LoadScene(300);
	if(key == "system.streamerMode")
		PushState({ "consoles", "games" });
}

void App::CmdSceneShow(int64_t id, const json &args)
{
	const std::string console = JsonString(args, "console");
	const json look = JsonValue<json>(args, "look", json::object());
	const int fadeMs = std::clamp(JsonValue<int>(args, "fade", 220), 0, 2000);
	renderer_.SetBackdropLook(ReadLook(look), fadeMs);
	if(args.contains("console"))
		sceneConsole_ = console;
	LoadScene(fadeMs);
	if(preview_.Running())
		preview_.Again(kPreviewTouch); // (its shades are the page's too)
	if(JsonValue<bool>(args, "home", false))
	{
		// (the next start begins with the console that always comes first, whichever is looked at now)
		std::string first = sceneConsole_;
		for(const auto &known : consoles_.All())
		{
			if(known.pinned && !known.hidden)
				first = known.id;
		}
		const json shown = { { "console", first }, { "look", look } };
		if(JsonValue<json>(settings_.UiJson(), kSceneShown, nullptr) != shown)
			settings_.SetUi(kSceneShown, shown);
	}
	Reply(id);
}

/// The user picks a picture of their own; it is copied, so that the original can go.
void App::CmdSceneChoose(int64_t id, const json &args)
{
	if(JsonValue<bool>(args, "remove", false))
	{
		scenes_.RemoveOwn();
		Reply(id);
		LoadScene(300);
		PushState({ "app" });
		return;
	}
	if(const std::string data = JsonString(args, "data"); !data.empty())
	{
		// (what an earlier version kept inside its settings: "data:image/jpeg;base64,...")
		std::vector<uint8_t> bytes;
		const size_t comma = data.find(',');
		if(comma == std::string::npos || !Base64Decode(std::string_view(data).substr(comma + 1), bytes))
		{
			ReplyError(id, "decode", "not a picture");
			return;
		}
		TakeOwnPicture(id, JsonValue<bool>(args, "use", false), [bytes = std::move(bytes)] { return LoadPicture(bytes, kOwnWidth, kOwnHeight); });
		return;
	}
	wil::com_ptr<IFileOpenDialog> dialog;
	if(FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
	{
		ReplyError(id, "failed", Tr("Le sélecteur de fichier n'a pas pu s'ouvrir.", "The file picker could not open."));
		return;
	}
	const COMDLG_FILTERSPEC types[] = { { L"Images", L"*.jpg;*.jpeg;*.png;*.webp;*.avif;*.heic;*.bmp;*.gif;*.tif;*.tiff" } };
	dialog->SetFileTypes(1, types);
	dialog->SetTitle(Widen(Tr("Choisir l'image de fond", "Choose the background picture")).c_str());
	wil::com_ptr<IShellItem> chosen;
	wil::unique_cotaskmem_string path;
	if(FAILED(dialog->Show(window_.Handle())) || FAILED(dialog->GetResult(&chosen)) || FAILED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &path)))
	{
		if(!shuttingDown_)
			Reply(id, { { "chosen", false } });
		return;
	}
	if(shuttingDown_)
		return;
	TakeOwnPicture(id, true, [file = std::filesystem::path(path.get())] { return LoadPicture(file, kOwnWidth, kOwnHeight); });
}

void App::TakeOwnPicture(int64_t id, bool use, std::function<std::shared_ptr<StillPicture>()> read)
{
	sceneWorker_.Post([this, id, use, read = std::move(read), to = scenes_.OwnFile()] {
		const auto picture = read();
		const bool written = picture && SavePicture(to, *picture, 92);
		MainThread::Post([this, id, use, written] {
			if(shuttingDown_)
				return;
			if(!written)
			{
				ReplyError(id, "decode", Tr("Cette image ne peut pas être lue.", "This picture cannot be read."));
				return;
			}
			scenes_.OwnNoted(EpochMs());
			Reply(id, { { "chosen", true } });
			if(use)
				ChangeSetting("scene.background", "own");
			LoadScene(300);
			PushState({ "app" });
		});
	});
}

// --------------------------------------------- the settings of the picture, seen on it

/// Not during a stream, which shows them on what is played.
void App::CmdPreviewStart(int64_t id, const json &args)
{
	previewSplit_ = std::clamp(JsonValue<float>(args, "split", previewSplit_), 0.0f, 1.0f);
	if((stream_ && stream_->Active()) || devPlayback_)
	{
		ReplyError(id, "busy", "a stream is running");
		return;
	}
	if(!previewWanted_)
	{
		previewWanted_ = true;
		// (the picture shown, or for a plain ground the one the console would have)
		const std::string console = sceneConsole_;
		const auto file = SceneFor(console).file;
		const bool played = scenes_.At(console) != 0 && !settings_.GetBool("system.streamerMode");
		sceneWorker_.Post([this, file, kept = played ? scenes_.File(console) : scenes_.GivenFile(console), given = scenes_.GivenFile(console)] {
			auto picture = file.empty() ? nullptr : LoadPicture(file, 1920, 1080);
			if(!picture)
				picture = LoadPicture(kept, 1920, 1080);
			if(!picture)
				picture = LoadPicture(given, 1920, 1080);
			MainThread::Post([this, picture] {
				if(shuttingDown_)
					return;
				const bool probe = std::exchange(probeAfterPreview_, false);
				if(previewWanted_ && !preview_.Running() && picture && !(stream_ && stream_->Active()) && !devPlayback_ && preview_.Start(*picture))
					ApplyRenderConfig();
				if(probe)
					renderer_.RequestRtxCapabilities();
			});
		});
	}
	Reply(id);
}

void App::CmdPreviewSplit(int64_t id, const json &args)
{
	previewSplit_ = std::clamp(JsonValue<float>(args, "split", 0.5f), 0.0f, 1.0f);
	if(preview_.Running())
		ApplyRenderConfig();
	Reply(id);
}

void App::CmdPreviewStop(int64_t id, const json &)
{
	StopPreview();
	Reply(id);
}

void App::StopPreview()
{
	previewWanted_ = false;
	previewTellAtMs_ = 0;
	previewMethod_.clear();
	if(!preview_.Running())
		return;
	preview_.Stop();
	ApplyRenderConfig();
}

/// The preview's own part of the picture's settings: what is chosen on one side, the stream's
/// picture on the other, over the whole window.
void App::PreviewConfig(RenderConfig &config)
{
	config.compare = true;
	// (the page gives a share of the window, the renderer takes one of the picture, whose sides
	// are cut when the window is narrower than it is)
	const SIZE client = window_.ClientSize();
	const double seen = client.cy > 0 ? std::clamp(static_cast<double>(client.cx) / client.cy / preview_.Shape(), 0.05, 1.0) : 1.0;
	config.compareSplit = static_cast<float>(0.5 + (previewSplit_ - 0.5) * seen);
	config.scaling = "fill";
	config.zoom = 100;
	config.frameGen = 1;
	config.streamFps = 60;
	config.pacing = "latency";
	config.vsync = true;
	config.reflex = false;
	config.keepSdr = false;
	// (the page's shades are laid over an ordinary picture)
	config.hdrOutput = "off";
	config.rtxHdr = false;
}

/// The picture goes through again with these settings; when what enlarges it changed, long
/// enough for its cost on this graphics card to be measured.
void App::RefreshPreview(const RenderConfig &config)
{
	const std::string method = config.upscaler + "|" + config.enlargeBefore + "|" + config.dlssModel + "|" + config.fsrVersion + "|" + std::to_string(config.vsrQuality)
			+ (config.dlss5Folder.empty() ? "" : "|dlss5");
	if(method == previewMethod_)
	{
		preview_.Again(kPreviewTouch);
		return;
	}
	previewMethod_ = method;
	MeasurePreview();
	Emit("preview", { { "measuring", true } });
}

/// Enough pictures for the cost of what enlarges them to be known, and the moment to tell it.
void App::MeasurePreview()
{
	preview_.Again(kPreviewMeasure);
	previewTellAtMs_ = SteadyMs() + kPreviewTellMs;
	UpdateTickRate();
}

void App::TellPreview()
{
	previewTellAtMs_ = 0;
	if(!preview_.Running())
		return;
	const RenderStats stats = renderer_.Stats();
	if(stats.outputWidth == 0 || renderer_.GraphicsWaiting())
	{
		MeasurePreview(); // (the graphics card's libraries are still loading)
		return;
	}
	Emit("preview", { { "measuring", false },
							{ "upscaler", stats.upscaler },
							{ "upscaleMs", std::round(stats.upscaleMs * 10.0) / 10.0 },
							{ "sourceWidth", stats.sourceWidth },
							{ "sourceHeight", stats.sourceHeight },
							{ "outWidth", stats.outputWidth },
							{ "outHeight", stats.outputHeight } });
}

void App::MapScenes()
{
	if(web_.Ready())
		web_.MapFolder(kScenesHost, scenes_.Folder().wstring());
}

} // namespace psr
