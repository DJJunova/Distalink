#include "capture/CaptureSession.h"

#include "app/MainThread.h"
#include "audio/AudioOutput.h"
#include "capture/CapturePicture.h"
#include "capture/CaptureSound.h"
#include "capture/CaptureVideo.h"
#include "input/InputHub.h"
#include "render/Renderer.h"
#include "util/Log.h"
#include "util/Text.h"

extern "C" {
#include <libavutil/frame.h>
}

#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>

namespace psr {

namespace {

constexpr int64_t kStatsIntervalMs = 250;
/// A card can take a moment to find its picture when it is opened, and when the console
/// changes the one it sends (HDR, another size: the screen goes black for two or three seconds).
constexpr int64_t kFirstPictureMs = 10000;
constexpr int64_t kQuietMs = 1500;
/// A card is ready long before NVIDIA's or AMD's technologies are loaded (two seconds): its
/// pictures only count from then on. Should they never be, the picture is shown all the same.
constexpr int64_t kGraphicsMs = 6000;
constexpr int64_t kSilentMs = 8000;
/// A card that has sent pictures for this long is back for good; one that gives the last it had
/// and falls silent again is not.
constexpr int64_t kSteadyMs = 3000;
/// How many formats are tried by themselves when the card refuses the best.
constexpr size_t kFormatsTried = 4;
/// Between two attempts at taking a card back.
constexpr int64_t kAgainMs = 3000;
/// A driver that does not let go of its card is not waited for longer than this.
constexpr int64_t kEndingMs = 6000;
constexpr DWORD kExitMs = 3000;
/// A session of ours that has just ended, or a program being closed, may still have it.
constexpr int64_t kLetGoMs = 3000;

int64_t NowUs()
{
	LARGE_INTEGER now, frequency;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	return now.QuadPart / frequency.QuadPart * 1000000 + now.QuadPart % frequency.QuadPart * 1000000 / frequency.QuadPart;
}

const char *CodeOf(CaptureProblem problem)
{
	switch(problem)
	{
		case CaptureProblem::Gone:
			return "card_missing";
		case CaptureProblem::InUse:
			return "card_in_use";
		case CaptureProblem::Refused:
			return "card_refused";
		case CaptureProblem::NoFormat:
			return "card_format";
		case CaptureProblem::NoSystem:
			return "card_system";
		case CaptureProblem::Silent:
			return "card_silent";
		default:
			return "card_failed";
	}
}

const char *WordsFor(CaptureProblem problem)
{
	switch(problem)
	{
		case CaptureProblem::Gone:
			return Tr("La carte de capture n'est pas branchée à ce PC, ou n'est plus reconnue. Vérifie son câble, puis réessaie.",
					"The capture card is not plugged into this PC, or is no longer recognised. Check its cable, then try again.");
		case CaptureProblem::InUse:
			return Tr("Un autre programme utilise la carte de capture (OBS, l'application du fabricant, un navigateur). Ferme-le, puis réessaie.",
					"Another program is using the capture card (OBS, the maker's application, a browser). Close it, then try again.");
		case CaptureProblem::Refused:
			return Tr("Windows interdit les caméras aux applications de bureau, et une carte de capture en est une pour lui. Dans Paramètres > "
					  "Confidentialité et sécurité > Caméra, autorise les applications de bureau, puis réessaie.",
					"Windows keeps cameras away from desktop applications, and a capture card is one to it. In Settings > Privacy & security > "
					"Camera, let desktop apps access your camera, then try again.");
		case CaptureProblem::NoFormat:
			return Tr("Cette carte ne propose aucun format d'image que Distalink sait lire.", "This card offers no picture format that Distalink can read.");
		case CaptureProblem::NoSystem:
			return Tr("Cette version de Windows n'a pas les composants multimédias qu'il faut. Installe le « Pack de fonctionnalités multimédias » "
					  "(Paramètres > Système > Fonctionnalités facultatives), puis réessaie.",
					"This edition of Windows lacks the media components needed. Install the \"Media Feature Pack\" (Settings > System > Optional "
					"features), then try again.");
		case CaptureProblem::Silent:
			return Tr("La carte n'envoie aucune image. Vérifie que la console est allumée et que son câble HDMI est dans l'entrée (IN) de la carte. "
					  "Sur une PS5, désactive aussi HDCP : Paramètres > Système > HDMI.",
					"The card sends no picture. Check that the console is on and that its HDMI cable is in the card's input (IN). On a PS5, also turn "
					"off HDCP: Settings > System > HDMI.");
		default:
			return Tr("La carte de capture n'a pas pu démarrer. Débranche-la, rebranche-la, puis réessaie.",
					"The capture card could not start. Unplug it, plug it back in, then try again.");
	}
}

/// "2160p60": what a session with a card is called, in the place of a profile's name.
std::string NameOf(const CaptureFormat &format)
{
	return std::format("{}p, {} {}", format.height, format.RoundFps(), Tr("i/s", "fps"));
}

/// Waits, and lets the windows DirectShow keeps on this thread answer meanwhile.
void WaitAwhile(HANDLE wake, DWORD ms)
{
	const ULONGLONG until = GetTickCount64() + ms;
	for(;;)
	{
		const ULONGLONG now = GetTickCount64();
		const DWORD left = now >= until ? 0 : static_cast<DWORD>(until - now);
		if(MsgWaitForMultipleObjects(1, &wake, FALSE, left, QS_ALLINPUT) != WAIT_OBJECT_0 + 1)
			return;
		MSG message;
		while(PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	}
}

} // namespace

struct CaptureSession::Card
{
	Card(CaptureSession *owner, uint64_t number, const StreamRequest &request)
		: session(owner), generation(number), renderer(owner->renderer_), audio(owner->audio_), autoReconnect(request.autoReconnect),
		  attempts(std::max(1, request.reconnectAttempts)), others(request.otherCards), options(request.capture)
	{
	}
	~Card() { CloseHandle(wake); }

	CaptureSession *const session;
	const uint64_t generation;
	Renderer *const renderer;
	AudioOutput *const audio;
	const bool autoReconnect;
	const int attempts;
	const std::vector<std::string> others;

	const HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	std::atomic<bool> stop{ false };
	/// The card is to be taken again, with other options.
	std::atomic<bool> renew{ false };
	std::atomic<CaptureProblem> lost{ CaptureProblem::None };

	std::mutex optionsMutex;
	CaptureOptions options;

	CapturePicture picture;
	/// Held while the sound output is used: a session that is over no longer touches it.
	std::mutex soundMutex;

	// (written by the thread the card calls)
	CapturePlaces places;
	int64_t firstPlace = 0; // (the count goes on when the card is taken again)
	int64_t lastPlace = -1;
	uint64_t missingBefore = 0;
	int64_t lastArrivalUs = 0;
	double everyUs = 0;

	std::atomic<int64_t> openedMs{ 0 };
	std::atomic<int64_t> lastPictureMs{ 0 };
	std::atomic<int64_t> firstPictureMs{ 0 }; // (since it was opened, or since it was silent)
	std::atomic<uint64_t> received{ 0 };
	std::atomic<uint64_t> missing{ 0 };
	std::atomic<uint64_t> damaged{ 0 };
	std::atomic<uint64_t> bytes{ 0 };
	std::atomic<double> jitterMs{ 0.0 };
	std::mutex infoMutex;
	VideoStreamInfo info;

	CaptureOptions Options()
	{
		std::lock_guard lock(optionsMutex);
		return options;
	}
	/// (held while the picture is told: of two changes, the last one stays)
	void Colours()
	{
		std::lock_guard lock(optionsMutex);
		picture.SetColours(options.range, options.matrix);
	}

	template <typename Function>
	void Post(Function task)
	{
		// (dropped once the application closes: see MainThread::Shutdown)
		MainThread::Post([owner = session, task = std::move(task)] { task(*owner); });
	}

	void OnFormat(const CaptureFormat &format, const CaptureColours &colours)
	{
		LogInfo("capture", "Pictures: {}, levels {}, matrix {}{}", format.Id(),
				colours.range == CaptureColours::Range::Full ? "0-255" : colours.range == CaptureColours::Range::Limited ? "16-235" : "not said",
				colours.matrix == CaptureColours::Matrix::Bt601        ? "BT.601"
						: colours.matrix == CaptureColours::Matrix::Bt709  ? "BT.709"
						: colours.matrix == CaptureColours::Matrix::Bt2020 ? "BT.2020"
																		   : "not said",
				colours.light == CaptureColours::Light::Pq ? ", HDR (PQ)" : "");
		if(!picture.Open(format, colours))
			LogError("capture", "Pictures in {} cannot be read", format.Id());
		missingBefore += places.Missing();
		firstPlace = lastPlace + 1;
		places.Start(format.Fps());
		everyUs = format.Fps() > 0.0 ? 1.0e6 / format.Fps() : 0.0;
		lastArrivalUs = 0;
		Post([number = generation, format](CaptureSession &self) { self.OnFormat(number, format); });
	}

	void OnPicture(const uint8_t *data, size_t size, ptrdiff_t stride, int64_t timeUs)
	{
		if(stop.load())
			return;
		const int64_t arrived = NowUs();
		if(lastArrivalUs != 0 && everyUs > 0.0)
		{
			const double off = std::abs(static_cast<double>(arrived - lastArrivalUs) - everyUs) / 1000.0;
			jitterMs = jitterMs.load() * 0.95 + std::min(off, 50.0) * 0.05;
		}
		lastArrivalUs = arrived;
		if(lastPictureMs.load() == 0 && renderer->GraphicsWaiting() && SteadyMs() - openedMs.load() < kGraphicsMs)
			return;
		// (counted even when it cannot be read: it had its place)
		lastPlace = firstPlace + places.Next(timeUs);
		missing = missingBefore + places.Missing();
		AVFrame *frame = picture.Convert(data, size, stride);
		if(!frame)
		{
			damaged++;
			return;
		}
		frame->pts = lastPlace;
		bytes += size;
		{
			std::lock_guard lock(infoMutex);
			info.width = frame->width;
			info.height = frame->height;
			info.tenBit = frame->format == AV_PIX_FMT_P010LE;
			info.hdr = frame->color_trc == AVCOL_TRC_SMPTE2084;
		}
		lastPictureMs = SteadyMs();
		received++;
		if(stop.load())
			av_frame_free(&frame);
		else
			renderer->SubmitFrame(frame);
	}

	void OnSoundFormat(uint32_t channels, uint32_t rate)
	{
		std::lock_guard lock(soundMutex);
		if(!stop.load())
			audio->Open(channels, rate);
	}

	void OnSound(const int16_t *pcm, size_t frames)
	{
		std::lock_guard lock(soundMutex);
		if(!stop.load())
			audio->Push(pcm, frames);
	}
};

CaptureSession::CaptureSession(Renderer *renderer, AudioOutput *audio, InputHub *input) : renderer_(renderer), audio_(audio), input_(input)
{
}

CaptureSession::~CaptureSession()
{
	Shutdown();
}

void CaptureSession::Changed()
{
	if(callbacks_.changed)
		callbacks_.changed();
}

StreamSnapshot CaptureSession::Snapshot() const
{
	StreamSnapshot snapshot;
	snapshot.phase = phase_;
	snapshot.consoleId = request_.console.id;
	snapshot.startedAtMs = startedAtEpochMs_;
	snapshot.errorCode = errorCode_;
	snapshot.errorMessage = errorMessage_;
	snapshot.errorCanRetry = true;
	snapshot.haveVideo = pushedHaveVideo_;
	snapshot.video = pushedVideo_;
	snapshot.fps = format_.RoundFps();
	snapshot.reconnectAttempt = attempt_;
	snapshot.reconnectAttempts = request_.reconnectAttempts;
	snapshot.carriesAudio = request_.capture.sound != "none";
	snapshot.cardPixels = CapturePixelsName(format_.pixels);
	return snapshot;
}

void CaptureSession::Start(StreamRequest request)
{
	if(Active())
		Abort();
	request_ = std::move(request);
	errorCode_.clear();
	errorMessage_.clear();
	attempt_ = 0;
	format_ = {};
	soundTroubleTold_ = false;
	startedAtEpochMs_ = 0;
	streamingSinceMs_ = 0;
	lastStatsMs_ = 0;
	lastFiguresMs_ = 0;
	lastReceived_ = lastMissing_ = 0;
	sumLossPct_ = 0;
	statSamples_ = 0;
	pushedHaveVideo_ = false;
	pushedVideo_ = {};

	LogInfo("capture", "Starting with {} (format {}, sound {}, levels {}, matrix {})", request_.capture.deviceName,
			request_.capture.format.empty() ? "automatic" : request_.capture.format,
			request_.capture.sound.empty() ? "its own" : request_.capture.sound == "none" ? "none" : "chosen", request_.capture.range, request_.capture.matrix);
	renderer_->SetStreaming(true);
	card_ = std::make_shared<Card>(this, ++generation_, request_);
	phase_ = StreamPhase::Connecting;
	// (the session before may still be letting go of the card: its thread is waited for there)
	thread_ = std::thread([this, card = card_, before = std::move(thread_)]() mutable {
		if(before.joinable())
		{
			if(WaitForSingleObject(before.native_handle(), static_cast<DWORD>(kEndingMs)) == WAIT_OBJECT_0)
				before.join();
			else
				before.detach(); // (its driver never answered: this one will say that the card is in use)
		}
		Run(card);
	});
	Changed();
}

void CaptureSession::Stop(bool)
{
	if(!card_ || !Active())
		return;
	if(phase_ == StreamPhase::Ending)
		return;
	card_->stop = true;
	SetEvent(card_->wake);
	const bool streaming = phase_ == StreamPhase::Streaming;
	phase_ = StreamPhase::Ending;
	endingSinceMs_ = SteadyMs();
	if(streaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void CaptureSession::ReleaseOutputs()
{
	renderer_->SetStreaming(false);
	if(card_)
	{
		// (stop is set: once this is held, nothing of the card opens the sound again)
		std::lock_guard lock(card_->soundMutex);
		audio_->Close();
	}
	else
		audio_->Close();
}

void CaptureSession::Abort()
{
	if(!card_)
		return;
	card_->stop = true;
	SetEvent(card_->wake);
	ReleaseOutputs();
	LogFigures();
	Summarize();
	card_.reset();
	++generation_; // (what its thread still says is about nobody)
	const bool streaming = phase_ == StreamPhase::Streaming;
	phase_ = StreamPhase::Idle;
	if(streaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void CaptureSession::Shutdown()
{
	if(card_)
	{
		card_->stop = true;
		SetEvent(card_->wake);
		ReleaseOutputs();
		LogFigures();
		card_.reset();
	}
	++generation_;
	if(thread_.joinable())
	{
		// (it only touches what it shares with nobody once told to stop: left behind, it does no harm)
		if(WaitForSingleObject(thread_.native_handle(), kExitMs) == WAIT_OBJECT_0)
			thread_.join();
		else
		{
			LogWarn("capture", "The card's driver does not answer: left behind");
			thread_.detach();
		}
	}
	phase_ = StreamPhase::Idle;
}

void CaptureSession::ClearError()
{
	if(phase_ != StreamPhase::Error)
		return;
	errorCode_.clear();
	errorMessage_.clear();
	phase_ = StreamPhase::Idle;
	Changed();
}

void CaptureSession::SetOptions(const CaptureOptions &options)
{
	if(!card_ || !Active() || options == request_.capture)
		return;
	const bool again = options.format != request_.capture.format || options.sound != request_.capture.sound;
	request_.capture = options;
	{
		std::lock_guard lock(card_->optionsMutex);
		card_->options = options;
	}
	card_->Colours();
	if(again)
	{
		card_->renew = true;
		SetEvent(card_->wake);
	}
}

void CaptureSession::OnOpened(uint64_t generation, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen)
{
	if(generation != generation_ || !card_)
		return;
	offered_ = offered;
	soundWithPictures_ = soundWithPictures;
	OnFormat(generation, chosen);
}

void CaptureSession::OnFormat(uint64_t generation, const CaptureFormat &format)
{
	if(generation != generation_ || !card_ || format == format_)
		return;
	format_ = format;
	// (what the rest of the application goes by: the pace of the pictures, the name of the session)
	request_.width = format.width;
	request_.height = format.height;
	request_.fps = std::max(1, format.RoundFps());
	request_.profileName = NameOf(format);
	if(opened_)
		opened_(request_.console.id, offered_, soundWithPictures_, format);
	Changed();
}

void CaptureSession::OnLive(uint64_t generation)
{
	if(generation != generation_ || !card_ || phase_ == StreamPhase::Ending || phase_ == StreamPhase::Streaming)
		return;
	const int64_t now = SteadyMs();
	if(streamingSinceMs_ == 0)
	{
		streamingSinceMs_ = now;
		startedAtEpochMs_ = EpochMs();
	}
	lastStatsMs_ = now;
	attempt_ = 0;
	phase_ = StreamPhase::Streaming;
	LogInfo("capture", "The picture is there");
	if(callbacks_.streaming)
		callbacks_.streaming(true);
	Changed();
}

void CaptureSession::OnQuiet(uint64_t generation, int attempt)
{
	if(generation != generation_ || !card_ || phase_ == StreamPhase::Ending)
		return;
	const bool streaming = phase_ == StreamPhase::Streaming;
	attempt_ = attempt;
	phase_ = StreamPhase::Reconnecting;
	if(streaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void CaptureSession::OnSoundTrouble(uint64_t generation, bool refused)
{
	if(generation != generation_ || !card_ || soundTroubleTold_ || !callbacks_.toast)
		return;
	soundTroubleTold_ = true;
	callbacks_.toast("warning", refused ? Tr("Windows interdit les entrées son aux applications de bureau : l'image arrive sans le son. Autorise-les dans Paramètres > "
											 "Confidentialité et sécurité > Microphone.",
												  "Windows keeps sound inputs away from desktop applications: the picture comes without its sound. Allow them in Settings > "
												  "Privacy & security > Microphone.")
										: Tr("Le son de la carte de capture n'a pas été trouvé. Choisis son entrée dans Réglages > Consoles, sur la page de la carte.",
												  "The capture card's sound was not found. Choose its input in Settings > Consoles, on the card's page."));
}

void CaptureSession::Summarize()
{
	if(streamingSinceMs_ == 0 || !callbacks_.summary)
		return;
	SessionSummary summary;
	summary.valid = true;
	summary.startedAtMs = startedAtEpochMs_;
	summary.durationSec = static_cast<int>((SteadyMs() - streamingSinceMs_) / 1000);
	summary.profileName = request_.profileName;
	summary.lossPct = statSamples_ > 0 ? sumLossPct_ / static_cast<double>(statSamples_) : 0.0;
	streamingSinceMs_ = 0;
	callbacks_.summary(request_.console.id, summary);
}

void CaptureSession::OnEnded(uint64_t generation, CaptureProblem problem)
{
	if(generation != generation_ || !card_)
		return;
	const bool streaming = phase_ == StreamPhase::Streaming;
	const bool asked = phase_ == StreamPhase::Ending || problem == CaptureProblem::None;
	card_->stop = true;
	ReleaseOutputs();
	LogFigures();
	Summarize();
	card_.reset();
	if(asked)
	{
		phase_ = StreamPhase::Idle;
		LogInfo("capture", "Ended");
	}
	else
	{
		errorCode_ = CodeOf(problem);
		errorMessage_ = WordsFor(problem);
		phase_ = StreamPhase::Error;
		LogWarn("capture", "Ended by a problem: {}", errorCode_);
	}
	if(streaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void CaptureSession::Tick()
{
	if(card_ && phase_ == StreamPhase::Ending && SteadyMs() - endingSinceMs_ > kEndingMs)
	{
		LogWarn("capture", "The card's driver takes too long to stop: the session ends without it");
		OnEnded(generation_, CaptureProblem::None);
		++generation_;
		return;
	}
	if(!card_ || phase_ != StreamPhase::Streaming)
		return;
	const int64_t now = SteadyMs();
	VideoStreamInfo info;
	{
		std::lock_guard lock(card_->infoMutex);
		info = card_->info;
	}
	if(info.width > 0
			&& (!pushedHaveVideo_ || info.width != pushedVideo_.width || info.height != pushedVideo_.height || info.tenBit != pushedVideo_.tenBit || info.hdr != pushedVideo_.hdr))
	{
		pushedHaveVideo_ = true;
		pushedVideo_ = info;
		Changed();
	}
	if(now - lastStatsMs_ >= kStatsIntervalMs)
		EmitStats(now);
	if(now - lastFiguresMs_ >= (lastFiguresMs_ == 0 ? 10000 : 60000) && now - streamingSinceMs_ >= 10000)
	{
		lastFiguresMs_ = now;
		LogFigures();
	}
}

void CaptureSession::LogFigures() const
{
	if(!card_ || card_->received.load() == 0)
		return;
	const RenderStats render = renderer_->Stats();
	LogInfo("capture", "Figures: {} pictures ({} missing, {} damaged), {:.2f} ms to read each, irregularity {:.2f} ms, shown {:.1f} fps ({} dropped), sound queue {:.0f} ms ({} resyncs)",
			card_->received.load(), card_->missing.load(), card_->damaged.load(), card_->picture.AverageMs(), card_->jitterMs.load(), render.fps, render.framesDropped,
			audio_->QueuedMs(), audio_->Resyncs());
}

void CaptureSession::EmitStats(int64_t now)
{
	lastStatsMs_ = now;
	const RenderStats render = renderer_->Stats();
	const uint64_t received = card_->received.load();
	const uint64_t missing = card_->missing.load() + card_->damaged.load();
	const uint64_t came = received - std::min(received, lastReceived_);
	const uint64_t lost = missing - std::min(missing, lastMissing_);
	lastReceived_ = received;
	lastMissing_ = missing;
	const double lossPct = came + lost > 0 ? static_cast<double>(lost) * 100.0 / static_cast<double>(came + lost) : 0.0;
	sumLossPct_ += lossPct;
	statSamples_++;

	double health = 100.0 - std::min(45.0, lossPct * 4.0);
	if(request_.fps > 0 && render.fps > 0.0 && now - streamingSinceMs_ > 3000)
		// (never the whole of it: a card at 120 on a 60 Hz display is no trouble)
		health -= std::min(30.0, std::max(0.0, 1.0 - render.fps / request_.fps - 0.04) * 100.0);
	health = std::clamp(health, 0.0, 100.0);
	const char *label = health >= 85.0 ? "excellent" : health >= 65.0 ? "good" : health >= 40.0 ? "unstable" : "poor";

	if(!callbacks_.stats)
		return;
	const auto round1 = [](double value) { return std::round(value * 10.0) / 10.0; };
	callbacks_.stats({ { "fps", round1(render.fps) },
			{ "bitrateMbps", 0 },
			{ "latencyMs", 0 },
			{ "jitterMs", round1(card_->jitterMs.load()) },
			{ "lossPct", std::round(lossPct * 100.0) / 100.0 },
			{ "framesLost", missing },
			{ "framesDropped", render.framesDropped },
			{ "decodeMs", round1(card_->picture.AverageMs()) },
			{ "upscaleMs", std::round(render.upscaleMs * 100.0) / 100.0 },
			{ "renderMs", std::round(render.renderMs * 100.0) / 100.0 },
			{ "displayFps", round1(render.displayFps) },
			{ "frameGen", round1(render.frameGen) },
			{ "frameGenDelayMs", round1(render.frameGenDelayMs) },
			{ "frameGenEngine", render.frameGenEngine },
			{ "frameGenCarried", std::round(render.frameGenCarried * 1000.0) / 1000.0 },
			{ "frameGenFrozen", std::round(render.frameGenFrozen * 10000.0) / 10000.0 },
			{ "displayDelayMs", round1(render.displayDelayMs) },
			{ "evenness", std::round(render.evenness * 1000.0) / 1000.0 },
			{ "frameGenGpuMs", std::round(render.frameGenGpuMs * 100.0) / 100.0 },
			{ "gameFps", round1(render.gameFps) },
			{ "health", static_cast<int>(std::lround(health)) },
			{ "healthLabel", label } });
}

// ------------------------------------------------------------------- the thread that holds the card

void CaptureSession::Run(const std::shared_ptr<Card> &card)
{
	SetThreadDescription(GetCurrentThread(), L"Distalink capture card");
	// (an apartment of its own, with its messages: some makers' DirectShow filters want one)
	const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

	const int64_t began = SteadyMs();
	bool everLive = false;
	bool older = false;
	int attempt = 0;
	std::vector<std::string> refused;
	CaptureProblem problem = CaptureProblem::None;
	while(!card->stop.load())
	{
		card->renew = false;
		card->lost = CaptureProblem::None;
		Held held;
		problem = Hold(card, older, refused, held);
		everLive = everLive || held.live;
		if(held.steady)
			attempt = 0;
		if(card->stop.load())
			break;
		if(problem == CaptureProblem::None)
			continue; // (to be taken again, as the user now wants it)

		if(!everLive)
		{
			if(problem == CaptureProblem::InUse && SteadyMs() - began < kLetGoMs)
			{
				WaitAwhile(card->wake, 700);
				continue;
			}
			// (nobody lets go of it. Or nobody has it: Windows answers the same when the USB port has
			// no room for so much, and the next format may pass)
			if(problem == CaptureProblem::InUse && !held.format.empty() && card->Options().format.empty() && refused.size() + 1 < kFormatsTried)
			{
				refused.push_back(held.format);
				continue;
			}
			// (Media Foundation opened it and got nothing out of it: the other way may. Not for a USB
			// card that is only silent: it follows the standard, and its console is off.)
			const bool usb = card->Options().device.starts_with("usb#");
			if(!older && (problem == CaptureProblem::Failed || (problem == CaptureProblem::Silent && !usb)))
			{
				LogInfo("capture", "Trying the card through DirectShow");
				older = true;
				continue;
			}
			break;
		}
		if(!card->autoReconnect || attempt >= card->attempts)
			break;
		attempt++;
		const uint64_t generation = card->generation;
		card->Post([generation, attempt](CaptureSession &self) { self.OnQuiet(generation, attempt); });
		LogInfo("capture", "Taking the card back: attempt {} of {}", attempt, card->attempts);
		const int64_t until = SteadyMs() + (attempt == 1 ? 500 : kAgainMs);
		while(!card->stop.load() && SteadyMs() < until)
			WaitAwhile(card->wake, 200);
	}
	if(SUCCEEDED(com))
		CoUninitialize();
	const uint64_t generation = card->generation;
	if(card->stop.load())
		problem = CaptureProblem::None;
	card->Post([generation, problem](CaptureSession &self) { self.OnEnded(generation, problem); });
}

/// From the opening of the card to its closing. None: it was asked to let go of it.
/// older: DirectShow was the way that worked, or is the one to try.
CaptureProblem CaptureSession::Hold(const std::shared_ptr<Card> &card, bool &older, const std::vector<std::string> &refused, Held &held)
{
	bool &live = held.live;
	const uint64_t generation = card->generation;
	const CaptureOptions options = card->Options();
	const std::vector<CaptureDevice> devices = ListCaptureDevices();
	const CaptureDevice *device = FindCaptureDevice(devices, options.device, options.deviceName, card->others);
	if(!device)
		return CaptureProblem::Gone;

	CaptureProblem problem = CaptureProblem::None;
	std::unique_ptr<CaptureVideo> video = OpenCaptureCard(*device, older, problem);
	if(!video)
		return problem;
	older = older || (!device->path.empty() && std::string_view(video->Way()) == "DirectShow");
	const std::vector<CaptureFormat> offered = OfferedCaptureFormats(video->Formats());
	card->Colours(); // (perhaps changed while the card was being opened)

	// The sound: the input of Windows that is part of the card, or what the card gives with its
	// pictures. (Not by itself for a webcam: that would be its microphone, played back in the room.)
	std::string input;
	bool together = false;
	bool own = false;
	if(options.sound != "none")
	{
		for(const CaptureSoundInput &one : ListCaptureSounds(*device))
		{
			if(options.sound.empty() ? !(one.ofCard && device->card) : one.id != options.sound)
				continue;
			input = one.id;
			own = one.ofCard;
			break;
		}
		if(input.empty() && options.sound.empty())
			together = video->HasSound();
		else if(input.empty())
			input = options.sound; // (not there now: tried again until it is)
	}
	LogInfo("capture", "{} through {}: {} formats; sound {}", device->name, video->Way(), offered.size(),
			!input.empty() ? "from an input of Windows" : together ? "with the pictures" : "none");

	// (as many as the card has; the picture is shown once it comes)
	card->openedMs = SteadyMs();
	card->lastPictureMs = 0;
	card->firstPictureMs = 0;
	CaptureVideo::Taker taker;
	taker.format = [card](const CaptureFormat &now, const CaptureColours &colours) { card->OnFormat(now, colours); };
	taker.picture = [card](const uint8_t *data, size_t size, ptrdiff_t stride, int64_t timeUs) { card->OnPicture(data, size, stride, timeUs); };
	taker.soundFormat = [card](uint32_t channels, uint32_t rate) { card->OnSoundFormat(channels, rate); };
	taker.sound = [card](const int16_t *pcm, size_t frames) { card->OnSound(pcm, frames); };
	taker.lost = [card](CaptureProblem why) {
		card->lost = why;
		SetEvent(card->wake);
	};
	// The format the user chose; left to the application, the best one, then the next when the card
	// refuses it (a driver can list what its USB port or its chip cannot do).
	std::vector<CaptureFormat> left = video->Formats();
	std::erase_if(left, [&](const CaptureFormat &one) { return std::find(refused.begin(), refused.end(), one.Id()) != refused.end(); });
	for(size_t tried = 1;; tried++)
	{
		const std::optional<CaptureFormat> format = ChooseCaptureFormat(left, options.format);
		if(!format)
			return refused.empty() ? CaptureProblem::NoFormat : CaptureProblem::InUse;
		held.format = format->Id();
		LogInfo("capture", "Taking {}", format->Id());
		card->Post([generation, offered, with = video->HasSound(), chosen = *format](CaptureSession &self) { self.OnOpened(generation, offered, with, chosen); });
		problem = video->Start(*format, together, taker);
		if(problem == CaptureProblem::None)
			break;
		if(!options.format.empty() || tried == kFormatsTried || card->stop.load() || (problem != CaptureProblem::Failed && problem != CaptureProblem::NoFormat))
			return problem;
		std::erase_if(left, [&](const CaptureFormat &one) { return one.Id() == format->Id(); });
		if(!BestCaptureFormat(left))
			return problem;
		video->Close();
		CaptureProblem again = CaptureProblem::None;
		video = OpenCaptureCard(*device, older, again);
		if(!video)
			return again;
	}

	CaptureSound sound;
	CaptureSound::Taker soundTaker;
	soundTaker.format = [card](uint32_t channels, uint32_t rate) { card->OnSoundFormat(channels, rate); };
	soundTaker.sound = [card](const int16_t *pcm, size_t frames) { card->OnSound(pcm, frames); };
	CaptureSound::How how;
	how.pairs = own && CaptureModel(device->id).starts_with("vid_534d&pid_2109");
	if(!input.empty())
		sound.Open(input, soundTaker, how);
	int64_t soundAgainMs = 0;
	bool soundTold = input.empty() && !together && options.sound.empty() && device->card;
	if(soundTold)
		card->Post([generation](CaptureSession &self) { self.OnSoundTrouble(generation, false); });

	const int64_t opened = SteadyMs();
	bool quiet = false;
	while(!card->stop.load() && !card->renew.load() && problem == CaptureProblem::None)
	{
		WaitAwhile(card->wake, live ? 100 : 15);
		video->Poll();
		problem = card->lost.load();
		if(problem != CaptureProblem::None)
			break;
		const int64_t now = SteadyMs();
		const int64_t last = card->lastPictureMs.load();
		held.steady = held.steady || (live && last - card->firstPictureMs.load() > kSteadyMs);
		if(last == 0)
		{
			if(now - opened > kFirstPictureMs)
				problem = CaptureProblem::Silent;
			continue;
		}
		if(!live || (quiet && now - last < kQuietMs))
		{
			live = true;
			quiet = false;
			card->firstPictureMs = last;
			card->Post([generation](CaptureSession &self) { self.OnLive(generation); });
		}
		else if(now - last > kSilentMs)
			problem = CaptureProblem::Silent;
		else if(!quiet && now - last > kQuietMs)
		{
			// (the console changes its picture, or was turned off: the card is kept, it may come back)
			quiet = true;
			LogInfo("capture", "No picture any more, waiting for it");
			card->Post([generation](CaptureSession &self) { self.OnQuiet(generation, 1); });
		}
		if(!input.empty() && sound.Failed())
		{
			if(soundAgainMs == 0)
				soundAgainMs = now + kAgainMs;
			else if(now >= soundAgainMs)
			{
				if(!std::exchange(soundTold, true))
					card->Post([generation, refused = sound.Refused()](CaptureSession &self) { self.OnSoundTrouble(generation, refused); });
				soundAgainMs = 0;
				sound.Open(input, soundTaker, how);
			}
		}
	}
	sound.Close();
	video->Close();
	return problem;
}

} // namespace psr
