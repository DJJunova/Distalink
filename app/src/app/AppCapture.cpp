// Capture cards in the application: which are plugged in, those the user added to the consoles,
// what each offers, and starting a session with one (CaptureSession).
#include "app/App.h"

#include "app/MainThread.h"
#include "capture/CaptureVideo.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <windows.h>

#include <objbase.h>

#include <cfgmgr32.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <mutex>
#include <thread>

namespace psr {

namespace {

/// Windows announces a card several times while it installs itself: looked at once it is quiet.
constexpr int64_t kSettleMs = 700;

DWORD CALLBACK OnCardNotice(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA, DWORD)
{
	if(action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL || action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL)
		MainThread::Post([due = static_cast<int64_t *>(context)] { *due = SteadyMs() + kSettleMs; });
	return ERROR_SUCCESS;
}

/// Work that goes through the cards' drivers: one at a time, away from the window, and never
/// waited for when the application closes (a driver may not answer). What it finds goes back
/// through MainThread::Post, which drops it by then. opens: it opens a card, which can take for
/// ever with a driver in trouble: looking at what is plugged in does not wait for it.
void OnCardThread(bool opens, std::function<void()> task)
{
	std::thread([opens, task = std::move(task)] {
		static std::mutex *turns = new std::mutex[2]; // (outlive everything)
		std::lock_guard lock(turns[opens ? 1 : 0]);
		SetThreadDescription(GetCurrentThread(), L"Distalink cards");
		const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		task();
		if(SUCCEEDED(com))
			CoUninitialize();
	}).detach();
}

json FormatJson(const CaptureFormat &format)
{
	return { { "id", format.Id() }, { "width", format.width }, { "height", format.height }, { "fps", format.RoundFps() },
		{ "pixels", CapturePixelsName(format.pixels) }, { "hdr", format.pixels == CapturePixels::P010 }, { "compressed", format.Compressed() } };
}

} // namespace

void App::InitCards()
{
	const auto &all = consoles_.All();
	if(std::any_of(all.begin(), all.end(), [](const ConsoleEntry &console) { return console.capture; }))
		RefreshCards();
}

/// From the first time cards matter: Windows says when one is plugged in or taken away.
void App::WatchCards()
{
	if(cardNotices_[0])
		return;
	const GUID classes[] = { KSCATEGORY_VIDEO_CAMERA, KSCATEGORY_VIDEO };
	for(size_t i = 0; i < std::size(classes); i++)
	{
		CM_NOTIFY_FILTER filter{};
		filter.cbSize = sizeof(filter);
		filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
		filter.u.DeviceInterface.ClassGuid = classes[i];
		if(CM_Register_Notification(&filter, &cardsDueMs_, OnCardNotice, &cardNotices_[i]) != CR_SUCCESS)
			cardNotices_[i] = nullptr;
	}
}

void App::StopCards()
{
	for(HCMNOTIFICATION &notice : cardNotices_)
	{
		if(notice)
			CM_Unregister_Notification(notice);
		notice = nullptr;
	}
}

void App::OnCardTick(int64_t now)
{
	if(cardsDueMs_ == 0 || now < cardsDueMs_)
		return;
	cardsDueMs_ = 0;
	RefreshCards([this] { Emit("cards", json::object()); });
}

/// Looks at what is plugged in (nothing is opened), then calls `then`.
void App::RefreshCards(std::function<void()> then)
{
	WatchCards();
	OnCardThread(false, [this, then = std::move(then)] {
		MainThread::Post([this, devices = ListCaptureDevices(), then] {
			if(shuttingDown_)
				return;
			cards_ = devices;
			ApplyCards();
			if(then)
				then();
		});
	});
}

/// The saved cards are there, or not; one that was plugged in elsewhere is known again.
void App::ApplyCards()
{
	bool changed = false;
	std::vector<std::string> taken;
	for(const auto &console : consoles_.All())
	{
		if(console.capture && std::any_of(cards_.begin(), cards_.end(), [&](const CaptureDevice &device) { return device.id == console.card.device; }))
			taken.push_back(console.card.device);
	}
	for(auto &console : consoles_.All())
	{
		if(!console.capture)
			continue;
		const CaptureDevice *device = FindCaptureDevice(cards_, console.card.device, console.card.deviceName, taken);
		if(device && device->id != console.card.device)
		{
			LogInfo("capture", "'{}' is on another port", console.name);
			console.card.device = device->id;
			taken.push_back(device->id);
			consoles_.MarkDirty();
		}
		const ConsoleStatus status = device ? ConsoleStatus::Ready : ConsoleStatus::Offline;
		if(device)
			console.lastSeenMs = EpochMs();
		if(console.status == status)
			continue;
		console.status = status;
		changed = true;
	}
	if(changed)
		ConsolesChanged();
}

/// The other cards the user added: one of the same model must not be taken for this one.
std::vector<std::string> App::OtherCards(const std::string &consoleId)
{
	std::vector<std::string> others;
	for(const auto &console : consoles_.All())
	{
		if(console.capture && console.id != consoleId)
			others.push_back(console.card.device);
	}
	return others;
}

bool App::StartCard(const ConsoleEntry &console, std::string &errorCode, std::string &errorMessage)
{
	if(AnotherSession(cardSession_.get()))
	{
		errorCode = "busy";
		errorMessage = Tr("Quitte d'abord le flux en cours.", "Leave the current stream first.");
		return false;
	}
	StreamRequest request;
	request.console = console;
	request.isCapture = true;
	request.capture = console.card;
	request.otherCards = OtherCards(console.id);
	request.autoReconnect = settings_.GetBool("net.autoReconnect");
	request.reconnectAttempts = settings_.GetInt("net.reconnectAttempts");
	resumeConsoleId_.clear();
	resumeAtMs_ = 0;
	++launchEpoch_;
	stream_ = cardSession_.get();
	LaunchStream(std::move(request));
	return true;
}

void App::OnCardOpened(const std::string &consoleId, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen)
{
	CardOffer &offer = cardOffers_[consoleId];
	offer.formats = offered;
	offer.soundWithPictures = soundWithPictures;
	offer.running = chosen.Id();
}

// --------------------------------------------------------------------- commands

void App::CmdCardsList(int64_t id, const json &)
{
	RefreshCards([this, id] {
		json list = json::array();
		for(const CaptureDevice &device : cards_)
		{
			json added = nullptr;
			for(const auto &console : consoles_.All())
			{
				if(console.capture && !console.hidden && console.card.device == device.id)
					added = console.id;
			}
			list.push_back({ { "id", device.id }, { "name", device.name }, { "card", device.card }, { "consoleId", added } });
		}
		Reply(id, list);
	});
}

void App::CmdCardsAdd(int64_t id, const json &args)
{
	const std::string wanted = JsonString(args, "id");
	const auto device = std::find_if(cards_.begin(), cards_.end(), [&](const CaptureDevice &one) { return one.id == wanted; });
	if(device == cards_.end())
	{
		ReplyError(id, "not_found", Tr("Cette carte n'est plus branchée.", "This card is no longer plugged in."));
		return;
	}
	ConsoleEntry &console = consoles_.AddCapture(device->id, device->name);
	console.hidden = false;
	console.status = ConsoleStatus::Ready;
	consoles_.MarkDirty();
	consoles_.Flush();
	LogInfo("capture", "'{}' added to the consoles", device->name);
	Reply(id, { { "consoleId", console.id } });
	ConsolesChanged();
}

/// What a card offers. It is opened for that, without capturing, unless it is being played.
void App::CmdCardsOffer(int64_t id, const json &args)
{
	const std::string consoleId = JsonString(args, "consoleId");
	const ConsoleEntry *console = consoles_.Find(consoleId);
	if(!console || !console->capture)
	{
		ReplyError(id, "not_found", Tr("Console inconnue.", "Unknown console."));
		return;
	}
	const bool playing = stream_ && stream_->Active() && stream_->Request().console.id == consoleId;
	// (its session is on the way to it, or lets go of it: both would want it at once)
	const bool opened = playing || (cardSession_ && cardSession_->Active());
	OnCardThread(true, [this, id, consoleId, opened, options = console->card, others = OtherCards(consoleId)] {
		const std::vector<CaptureDevice> devices = ListCaptureDevices();
		const CaptureDevice *device = FindCaptureDevice(devices, options.device, options.deviceName, others);
		std::vector<CaptureFormat> formats;
		std::vector<CaptureSoundInput> sounds;
		bool withPictures = false;
		CaptureProblem problem = device ? CaptureProblem::None : CaptureProblem::Gone;
		if(device)
		{
			sounds = ListCaptureSounds(*device);
			if(!opened)
			{
				if(const auto video = OpenCaptureCard(*device, false, problem))
				{
					formats = OfferedCaptureFormats(video->Formats());
					withPictures = video->HasSound();
				}
			}
		}
		const bool card = device && device->card;
		MainThread::Post([this, id, consoleId, opened, card, withPictures, problem, formats = std::move(formats), sounds = std::move(sounds)] {
			if(shuttingDown_)
				return;
			CardOffer &offer = cardOffers_[consoleId];
			if(!opened && problem == CaptureProblem::None)
			{
				offer.formats = formats;
				offer.soundWithPictures = withPictures;
			}
			json list = json::array();
			for(const CaptureFormat &format : offer.formats)
				list.push_back(FormatJson(format));
			json inputs = json::array();
			std::string own; // (the one taken when the choice is left to the application)
			for(const CaptureSoundInput &input : sounds)
			{
				inputs.push_back({ { "id", input.id }, { "name", input.name } });
				if(input.ofCard && own.empty() && card)
					own = input.name;
			}
			const std::optional<CaptureFormat> best = BestCaptureFormat(offer.formats);
			Reply(id, { { "formats", std::move(list) }, { "best", best ? json(best->Id()) : json(nullptr) },
							  { "running", stream_ && stream_->Active() && stream_->Request().console.id == consoleId ? json(offer.running) : json(nullptr) },
							  { "sounds", std::move(inputs) }, { "ownSound", own }, { "soundWithPictures", card && offer.soundWithPictures },
							  { "problem", problem == CaptureProblem::Gone ? json("missing") : problem == CaptureProblem::InUse ? json("inUse")
											  : problem == CaptureProblem::Refused ? json("refused") : problem == CaptureProblem::None ? json(nullptr) : json("failed") } });
			// (it came or went without a word from Windows: the list of consoles is told)
			const ConsoleEntry *now = consoles_.Find(consoleId);
			if(now && (now->status == ConsoleStatus::Ready) == (problem == CaptureProblem::Gone))
				RefreshCards();
		});
	});
}

/// The part of consoles.update that is about a card. false: refused (already answered).
bool App::PatchCard(int64_t id, ConsoleEntry &console, const json &patch)
{
	CaptureOptions options = console.card;
	options.format = JsonString(patch, "format", options.format);
	options.sound = JsonString(patch, "sound", options.sound);
	options.range = JsonString(patch, "range", options.range);
	options.matrix = JsonString(patch, "matrix", options.matrix);
	const auto among = [](const std::string &value, std::initializer_list<const char *> known) {
		return std::any_of(known.begin(), known.end(), [&](const char *one) { return value == one; });
	};
	if(!console.capture || (!options.format.empty() && !ParseCaptureFormat(options.format)) || options.sound.size() > 500
			|| !among(options.range, { "auto", "limited", "full" }) || !among(options.matrix, { "auto", "601", "709", "2020" }))
	{
		ReplyError(id, "invalid", Tr("Ce réglage de la carte n'est pas valide.", "This setting of the card is not valid."));
		return false;
	}
	console.card = options;
	if(cardSession_->Active() && cardSession_->Request().console.id == console.id)
		cardSession_->SetOptions(options);
	return true;
}

} // namespace psr
