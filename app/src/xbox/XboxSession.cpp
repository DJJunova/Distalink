#include "xbox/XboxSession.h"

#include "app/MainThread.h"
#include "audio/AudioOutput.h"
#include "input/InputHub.h"
#include "render/Renderer.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"
#include "xbox/XboxAccount.h"
#include "xbox/XboxApi.h"

#include <rtc/rtc.hpp>

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <iterator>
#include <sstream>

namespace psr {

namespace {

constexpr int64_t kStatsIntervalMs = 250;
constexpr int64_t kKeepaliveMs = 30 * 1000;
constexpr int64_t kInputHeartbeatMs = 50;
constexpr int64_t kReportEveryMs = 1000;
constexpr int64_t kProvisionTimeoutMs = 90 * 1000;
constexpr int64_t kAnswerTimeoutMs = 30 * 1000;
constexpr int64_t kConnectTimeoutMs = 25 * 1000;
constexpr int64_t kSilenceTimeoutMs = 8 * 1000;
// No new picture for this long (from the start, or since the last one): a
// keyframe is asked for; for the longer one, the session is ended rather than
// left on a black screen (the sound alone keeps the silence watch above content).
constexpr int64_t kPictureNudgeMs = 3 * 1000;
constexpr int64_t kNoPictureTimeoutMs = 20 * 1000;
// What the session asks the console for when the profile leaves the bitrate on
// "automatic" (the console's own choice stays the limit).
constexpr uint64_t kDefaultRembBps = 30'000'000;
// The access key every client sends on the control channel (a constant of the protocol).
constexpr char kAccessKey[] = "4BDB3609-C1F1-4195-9B37-FEFF45DA8B8E";

/// The libdatachannel log, in ours (once per process).
void RouteNetworkLog()
{
	static std::once_flag once;
	std::call_once(once, [] {
		rtc::InitLogger(rtc::LogLevel::Warning, [](rtc::LogLevel level, rtc::string message) {
			if(level <= rtc::LogLevel::Error)
				LogWarn("webrtc", "{}", message);
			else
				LogInfo("webrtc", "{}", message);
		});
	});
}

int TimezoneOffsetMinutes()
{
	TIME_ZONE_INFORMATION zone{};
	const DWORD kind = GetTimeZoneInformation(&zone);
	LONG bias = zone.Bias;
	if(kind == TIME_ZONE_ID_DAYLIGHT)
		bias += zone.DaylightBias;
	else if(kind == TIME_ZONE_ID_STANDARD)
		bias += zone.StandardBias;
	return -static_cast<int>(bias);
}

/// "a=candidate:..." or "candidate:..." → "candidate:...".
std::string CandidateLine(std::string text)
{
	text = Trim(text);
	if(StartsWith(text, "a="))
		text.erase(0, 2);
	return text;
}

/// The eight 16-bit groups of an IPv6 address (false when it is not one).
bool ParseIpv6(const std::string &text, std::array<uint16_t, 8> &groups)
{
	groups.fill(0);
	const size_t gap = text.find("::");
	auto parsePart = [](const std::string &part, std::vector<uint16_t> &out) {
		size_t start = 0;
		while(start < part.size())
		{
			size_t end = part.find(':', start);
			if(end == std::string::npos)
				end = part.size();
			const std::string group = part.substr(start, end - start);
			if(group.empty() || group.size() > 4 || group.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
				return false;
			out.push_back(static_cast<uint16_t>(std::stoul(group, nullptr, 16)));
			start = end + 1;
		}
		return true;
	};
	std::vector<uint16_t> head, tail;
	if(gap == std::string::npos)
	{
		if(!parsePart(text, head) || head.size() != 8)
			return false;
	}
	else
	{
		if(!parsePart(text.substr(0, gap), head) || !parsePart(text.substr(gap + 2), tail) || head.size() + tail.size() > 7)
			return false;
	}
	for(size_t i = 0; i < head.size(); i++)
		groups[i] = head[i];
	for(size_t i = 0; i < tail.size(); i++)
		groups[8 - tail.size() + i] = tail[i];
	return true;
}

/// For a Teredo address (2001:0000::/32), the public IPv4 address and port it
/// carries, obfuscated (RFC 4380). Remote play through the internet reaches the
/// console there (the reference clients add these two candidates).
bool TeredoEndpoint(const std::string &address, std::string &ipv4, uint16_t &port)
{
	std::array<uint16_t, 8> g{};
	if(!ParseIpv6(address, g) || g[0] != 0x2001 || g[1] != 0x0000)
		return false;
	const uint32_t client = ~((static_cast<uint32_t>(g[6]) << 16) | g[7]);
	port = static_cast<uint16_t>(~g[5]);
	ipv4 = std::format("{}.{}.{}.{}", (client >> 24) & 0xFF, (client >> 16) & 0xFF, (client >> 8) & 0xFF, client & 0xFF);
	return true;
}

/// The payload types an answer gives to a codec in one m-section ("H264", "opus"),
/// and the RTX types that repeat them.
void PayloadTypes(const std::string &sdp, const std::string &media, const std::string &codec, std::set<int> &types, std::map<int, int> *rtx)
{
	std::istringstream in(sdp);
	std::string line;
	bool inside = false;
	std::set<int> rtxTypes;
	std::map<int, int> apt;
	while(std::getline(in, line))
	{
		if(!line.empty() && line.back() == '\r')
			line.pop_back();
		if(StartsWith(line, "m="))
		{
			inside = StartsWith(line, "m=" + media + " ");
			continue;
		}
		if(!inside)
			continue;
		if(StartsWith(line, "a=rtpmap:"))
		{
			const size_t space = line.find(' ');
			if(space == std::string::npos)
				continue;
			const int pt = std::atoi(line.substr(9, space - 9).c_str());
			const std::string name = ToLower(line.substr(space + 1));
			if(StartsWith(name, ToLower(codec) + "/"))
				types.insert(pt);
			else if(StartsWith(name, "rtx/"))
				rtxTypes.insert(pt);
		}
		else if(StartsWith(line, "a=fmtp:"))
		{
			const size_t space = line.find(' ');
			const size_t aptAt = line.find("apt=");
			if(space == std::string::npos || aptAt == std::string::npos)
				continue;
			apt[std::atoi(line.substr(7, space - 7).c_str())] = std::atoi(line.substr(aptAt + 4).c_str());
		}
	}
	if(rtx)
		for(const int pt : rtxTypes)
			if(apt.count(pt) && types.count(apt[pt]))
				(*rtx)[pt] = apt[pt];
}

std::string MessageEnvelope(const std::string &target, const json &content)
{
	return JsonDump({ { "type", "Message" }, { "content", JsonDump(content) }, { "id", XboxApi::NewUuid() }, { "target", target }, { "cv", "" } });
}

/// Text from a data channel message (the console sends text; some clients add NULs).
std::string MessageText(const rtc::message_variant &message)
{
	std::string text;
	if(std::holds_alternative<rtc::string>(message))
		text = std::get<rtc::string>(message);
	else
	{
		const auto &bytes = std::get<rtc::binary>(message);
		text.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
	}
	text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
	return text;
}

// The network library throws from send() when the channel closed after the
// check (its threads close it while ours are sending), or for a message above
// the peer's size limit: neither may end the program from the pump or the
// controller thread, which have nothing above them to catch it.
bool SendText(const std::shared_ptr<rtc::DataChannel> &channel, const std::string &text)
{
	if(!channel || !channel->isOpen())
		return false;
	// Every client sends its messages as bytes (UTF-8), never as text frames.
	try
	{
		return channel->send(reinterpret_cast<const std::byte *>(text.data()), text.size());
	}
	catch(const std::exception &e)
	{
		LogInfo("xbox", "A message could not be sent: {}", e.what());
		return false;
	}
}

bool SendBytes(const std::shared_ptr<rtc::DataChannel> &channel, const std::vector<uint8_t> &bytes)
{
	if(!channel || !channel->isOpen())
		return false;
	// (no log: the controls go out hundreds of times a second while a session closes)
	try
	{
		return channel->send(reinterpret_cast<const std::byte *>(bytes.data()), bytes.size());
	}
	catch(const std::exception &)
	{
		return false;
	}
}

uint32_t RandomSsrc()
{
	LARGE_INTEGER counter{};
	QueryPerformanceCounter(&counter);
	return static_cast<uint32_t>(counter.QuadPart * 2654435761u) | 1u;
}

} // namespace

/// Everything one session shares with its threads. Owned jointly by the session
/// and the threads, so a stop never pulls it from under a callback.
struct XboxSession::Link : std::enable_shared_from_this<XboxSession::Link>
{
	Link(XboxSession *owner, uint64_t generation, StreamRequest request)
		: owner(owner), generation(generation), request(std::move(request)), device(owner->device_), renderer(owner->renderer_),
		  audioOut(owner->audio_), inputHub(owner->input_)
	{
	}

	XboxSession *owner;
	const uint64_t generation;
	const StreamRequest request;
	// What the threads use of the application, copied here: a control thread left
	// to finish on its own (application exit) never reads the session object again.
	D3DDevice *const device;
	Renderer *const renderer;
	AudioOutput *const audioOut;
	InputHub *const inputHub;
	const int64_t startMs = SteadyMs();
	double Now() const { return static_cast<double>(SteadyMs() - startMs); }

	std::atomic<bool> stop{ false };
	std::atomic<bool> sleepConsole{ false };
	std::atomic<bool> finished{ false };
	std::mutex mutex;
	std::condition_variable wake;

	// network objects (set up on the control thread; pc read elsewhere under mutex)
	std::shared_ptr<rtc::PeerConnection> pc;
	std::shared_ptr<rtc::DataChannel> input, chat, control, message;
	std::shared_ptr<rtc::Track> video, audio;
	std::string offer;
	std::vector<std::string> candidates;
	bool gathered = false;
	std::atomic<bool> connected{ false };
	std::atomic<bool> broken{ false };
	std::atomic<bool> handshaken{ false };
	std::atomic<bool> live{ false };
	/// The control channel's first messages went out (see GreetControl).
	std::atomic<bool> controlGreeted{ false };
	/// The console warned that the player is idle: a keep-alive now.
	std::atomic<bool> keepaliveNow{ false };
	std::string endCode;
	std::string endMessage;

	// media (the receivers exist before any callback that uses them is set)
	std::unique_ptr<H264Receiver> videoRx;
	std::atomic<uint32_t> pictureTimestamp{ 0 }; // the last picture's, on the stream's clock
	std::atomic<bool> pictureSeen{ false };
	std::unique_ptr<OpusReceiver> audioRx;
	VideoDecoder decoder;
	std::atomic<bool> audioOpen{ false };
	// Held by the sound's sink while it checks the halt and plays; CloseMedia passes
	// through it (as the decoder's own lock does for the picture).
	std::mutex audioSinkMutex;
	std::atomic<int64_t> lastMediaMs{ 0 };
	std::atomic<uint32_t> videoSsrc{ 0 };
	std::atomic<uint32_t> audioSsrc{ 0 };
	uint32_t ourVideoSsrc = RandomSsrc();
	uint32_t ourAudioSsrc = RandomSsrc();
	std::atomic<uint32_t> lastSr{ 0 };
	std::atomic<int64_t> lastSrAtMs{ 0 };
	std::atomic<uint64_t> audioBytes{ 0 };

	// controls
	std::mutex inputMutex;
	XboxInputEncoder encoder;
	XboxPad pad;
	bool padSent = false;
	/// The input channel's first packet went out: the controls only follow it.
	bool inputGreeted = false;
	int64_t lastInputMs = 0;
	std::vector<XboxFrameTiming> timings;
	// rumble: on until, next start, starts left
	std::mutex rumbleMutex;
	XboxRumble rumble;
	int64_t rumbleOffAtMs = 0;
	int64_t rumbleNextAtMs = 0;
	int rumbleRepeats = 0;
	bool rumbling = false;
	std::atomic<bool> rumbleLogged{ false };

	// text typed on this PC for the console's keyboard
	std::mutex keyboardMutex;
	std::string keyboardTransaction;

	std::thread pump;

	void Post(std::function<void(XboxSession &)> task)
	{
		XboxSession *self = owner;
		const uint64_t id = generation;
		MainThread::Post([self, id, task = std::move(task)] {
			if(self->link_ && self->link_->generation == id)
				task(*self);
		});
	}
	// The flags the control thread waits on change under the mutex: one set between
	// its check and its wait would otherwise go unnoticed until the wait times out.
	void End(const std::string &code, const std::string &text)
	{
		{
			std::lock_guard lock(mutex);
			if(endCode.empty())
			{
				endCode = code;
				endMessage = text;
			}
			broken = true;
		}
		wake.notify_all();
	}
	/// Asks the threads to stop.
	void Halt()
	{
		{
			std::lock_guard lock(mutex);
			stop = true;
		}
		wake.notify_all();
	}
	bool Wait(int64_t ms)
	{
		std::unique_lock lock(mutex);
		return !wake.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop.load() || broken.load(); });
	}
	bool Halted() const { return stop.load() || broken.load(); }

	/// The picture and the sound stop here, once the session is halted: the
	/// connection is closed (its threads stop calling back) and so is the decoder;
	/// once this returns, no picture or sound of this session reaches the renderer
	/// or the sound output. Any thread, as often as needed.
	void CloseMedia()
	{
		std::shared_ptr<rtc::PeerConnection> peer;
		{
			std::lock_guard lock(mutex);
			peer = pc;
		}
		if(peer)
		{
			try
			{
				peer->close();
			}
			catch(const std::exception &)
			{
			}
		}
		// (waits for a picture being decoded: after it, Submit hands nothing on)
		decoder.Close();
		// (and for a sound packet being played: any later one sees the halt)
		{
			std::lock_guard sink(audioSinkMutex);
		}
	}

	// Each channel opens on its own acknowledgement: the first messages of the
	// control and input channels go out once the message channel has shaken hands
	// and that channel is open, whichever comes last (both sides call these).
	void GreetControl()
	{
		if(!handshaken.load() || !control || !control->isOpen() || controlGreeted.exchange(true))
			return;
		SendText(control, JsonDump({ { "message", "authorizationRequest" }, { "accessKey", kAccessKey } }));
		SendText(control, JsonDump({ { "message", "gamepadChanged" }, { "gamepadIndex", 0 }, { "wasAdded", true } }));
	}
	void GreetInput()
	{
		if(!handshaken.load() || !input || !input->isOpen())
			return;
		std::lock_guard lock(inputMutex);
		if(inputGreeted)
			return;
		inputGreeted = true;
		SendBytes(input, encoder.ClientMetadata(Now(), 1));
	}

	/// One report of the controls: the pad as it is now, with the pictures'
	/// timings. Numbered and sent under one lock, so the reports reach the console
	/// in their order and none carries an older pad than the one before it.
	void SendInput()
	{
		std::lock_guard lock(inputMutex);
		if(!live.load() || !inputGreeted || Halted())
			return;
		const std::vector<uint8_t> packet = encoder.Report(Now(), { pad }, timings);
		timings.clear();
		lastInputMs = SteadyMs();
		SendBytes(input, packet);
	}
};

// ------------------------------------------------------------------ main thread

XboxSession::XboxSession(D3DDevice *device, Renderer *renderer, AudioOutput *audio, InputHub *input)
	: device_(device), renderer_(renderer), audio_(audio), input_(input)
{
}

XboxSession::~XboxSession()
{
	Shutdown();
}

void XboxSession::SetPhase(StreamPhase phase)
{
	phase_ = phase;
}

void XboxSession::Changed()
{
	if(callbacks_.changed)
		callbacks_.changed();
}

StreamSnapshot XboxSession::Snapshot() const
{
	StreamSnapshot snapshot;
	snapshot.phase = phase_;
	snapshot.consoleId = request_.console.id;
	snapshot.profileId = request_.profileId;
	snapshot.startedAtMs = startedAtEpochMs_;
	snapshot.errorCode = errorCode_;
	snapshot.errorMessage = errorMessage_;
	snapshot.errorCanRetry = errorCanRetry_;
	snapshot.haveVideo = pushedHaveVideo_;
	snapshot.video = pushedVideo_;
	snapshot.fps = request_.fps;
	snapshot.keyboardOpen = keyboardOpen_;
	snapshot.keyboardText = keyboardText_;
	snapshot.internet = false;
	snapshot.requestedBitrateKbps = request_.bitrateKbps;
	return snapshot;
}

void XboxSession::Start(StreamRequest request)
{
	if(Active())
		Abort();
	request_ = std::move(request);
	// A session of ours still ending on this console (its polite ending ran late)
	// must not put it to sleep under the new one.
	if(auto previous = previous_.lock(); previous && previous->request.xbox.serverId == request_.xbox.serverId)
		previous->sleepConsole = false;
	errorCode_.clear();
	errorMessage_.clear();
	errorCanRetry_ = false;
	keyboardOpen_ = false;
	keyboardText_.clear();
	startedAtEpochMs_ = 0;
	streamingSinceMs_ = 0;
	lastFiguresMs_ = 0;
	endingSinceMs_ = 0;
	lastStatsMs_ = 0;
	lastBytes_ = lastExpected_ = lastLost_ = 0;
	badSinceMs_ = 0;
	unstableReported_ = false;
	sumLatencyMs_ = sumLossPct_ = sumBitrateMbps_ = 0;
	statSamples_ = 0;
	pushedHaveVideo_ = false;
	pushedVideo_ = {};

	RouteNetworkLog();
	// The renderer paces and shows the stream's pictures from now on.
	renderer_->SetStreaming(true);
	auto link = std::make_shared<Link>(this, ++generation_, request_);
	link_ = link;
	SetPhase(request_.xbox.wake ? StreamPhase::Waking : StreamPhase::Connecting);
	LogInfo("xbox", "Starting a session with {} ({}){}", request_.console.name, request_.xbox.osName == "android" ? "720p" : "1080p",
			request_.xbox.wake ? ", waking it first" : "");
	if(control_.joinable())
		control_.detach();
	control_ = std::thread([this, link] {
		try
		{
			ControlMain(link);
		}
		catch(const std::exception &e)
		{
			// Last resort (nothing there is expected to throw): the session ends with
			// an error, not the whole program. The pump is stopped and joined first:
			// a thread still joinable when the link goes would end the program too.
			LogError("xbox", "The session's control thread failed: {}", e.what());
			link->End("failed", Tr("La session Xbox s'est arrêtée sur une erreur inattendue.", "The Xbox session stopped on an unexpected error."));
			if(link->pump.joinable())
				link->pump.join();
			link->CloseMedia();
			std::string code, message;
			{
				std::lock_guard lock(link->mutex);
				code = link->stop.load() ? std::string() : link->endCode;
				message = link->endMessage;
			}
			link->finished = true;
			const uint64_t generation = link->generation;
			link->Post([generation, code, message](XboxSession &self) { self.OnEnded(generation, code, message); });
		}
	});
	Changed();
}

void XboxSession::Stop(bool sleepConsole)
{
	if(!link_ || phase_ == StreamPhase::Idle || phase_ == StreamPhase::Error)
		return;
	link_->sleepConsole = sleepConsole;
	link_->Halt();
	if(phase_ != StreamPhase::Ending)
	{
		if(phase_ == StreamPhase::Streaming && callbacks_.streaming)
			callbacks_.streaming(false);
		input_->SetStateSink(nullptr);
		SetPhase(StreamPhase::Ending);
		endingSinceMs_ = SteadyMs();
		Changed();
	}
}

void XboxSession::ReleaseOutputs()
{
	renderer_->SetStreaming(false);
	audio_->Close();
	input_->SetStateSink(nullptr);
	input_->StopFeedback();
	// (the console's keyboard belonged to the session too)
	keyboardOpen_ = false;
	keyboardText_.clear();
}

void XboxSession::Abort()
{
	if(!link_)
		return;
	// Its threads are told first, so none of them starts anything (a vibration, a
	// picture) once the outputs are given back below; the connection and the
	// decoder close now, not after the servers are told, as the next session may
	// take the renderer and the sound at once. An aborted session never puts the
	// console to sleep: another one follows.
	link_->sleepConsole = false;
	link_->Halt();
	link_->CloseMedia();
	ReleaseOutputs();
	const bool wasStreaming = phase_ == StreamPhase::Streaming;
	input_->SetStateSink(nullptr);
	Summarize();
	previous_ = link_;
	link_.reset();
	if(control_.joinable())
		control_.detach();
	SetPhase(StreamPhase::Idle);
	if(wasStreaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void XboxSession::Shutdown()
{
	LogFigures();
	std::shared_ptr<Link> link = link_;
	if(link)
	{
		link->Halt();
		// The picture and the sound stop now: if the control thread is left to finish
		// on its own below, nothing of this session reaches the renderer or the sound
		// the application is about to destroy.
		link->CloseMedia();
	}
	ReleaseOutputs();
	link_.reset();
	if(control_.joinable())
	{
		// The polite ending (the server told; the connection is closed already) takes
		// a moment: waited for, a little, so the console is not left with a session
		// that only expires later.
		for(int i = 0; i < 40 && link && !link->finished.load(); i++)
			Sleep(50);
		if(link && link->finished.load())
			control_.join();
		else
			control_.detach();
	}
	phase_ = StreamPhase::Idle;
}

void XboxSession::ClearError()
{
	if(phase_ != StreamPhase::Error)
		return;
	errorCode_.clear();
	errorMessage_.clear();
	SetPhase(StreamPhase::Idle);
	Changed();
}

void XboxSession::Fail(const std::string &code, const std::string &message, bool canRetry)
{
	LogWarn("xbox", "Session failed: {} ({})", message, code);
	const bool wasStreaming = phase_ == StreamPhase::Streaming;
	ReleaseOutputs();
	errorCode_ = code;
	errorMessage_ = message;
	errorCanRetry_ = canRetry;
	SetPhase(StreamPhase::Error);
	if(wasStreaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

void XboxSession::OnLive(uint64_t generation)
{
	if(!link_ || link_->generation != generation || phase_ == StreamPhase::Ending)
		return;
	const int64_t now = SteadyMs();
	streamingSinceMs_ = now;
	lastStatsMs_ = now;
	if(startedAtEpochMs_ == 0)
		startedAtEpochMs_ = EpochMs();
	std::weak_ptr<Link> weak = link_;
	input_->SetHapticIntensity(PSR_INTENSITY_STRONG);
	input_->SetStateSink([weak](const psr_controller_state &state) {
		std::shared_ptr<Link> link = weak.lock();
		if(!link)
			return;
		const XboxPad pad = XboxPadFrom(state);
		{
			std::lock_guard lock(link->inputMutex);
			if(link->padSent && pad == link->pad)
				return;
			link->pad = pad;
			link->padSent = true;
		}
		link->SendInput();
	});
	SetPhase(StreamPhase::Streaming);
	LogInfo("xbox", "Streaming");
	if(callbacks_.streaming)
		callbacks_.streaming(true);
	Changed();
}

void XboxSession::LogFigures() const
{
	if(!link_ || !link_->videoRx)
		return;
	const H264Receiver::Stats video = link_->videoRx->GetStats();
	const RenderStats render = renderer_->Stats();
	LogInfo("xbox", "Figures: {} pictures received, {} decoded ({} errors), {} not decoded (missing data), {} of {} packets lost, {} repaired, "
					"{} sound packets ({} lost), shown {:.1f} fps",
			video.frames, link_->decoder.DecodedFrames(), link_->decoder.Errors(), video.framesDropped, video.lost, video.expected, video.recovered,
			link_->audioRx ? link_->audioRx->Packets() : 0, link_->audioRx ? link_->audioRx->Lost() : 0, render.fps);
}

void XboxSession::Summarize()
{
	// The summary of a session that showed something, once: every way a session
	// ends comes through here (the control thread's report, an abort, an ending
	// that ran late).
	if(streamingSinceMs_ == 0 || !callbacks_.summary)
		return;
	SessionSummary summary;
	summary.valid = true;
	summary.startedAtMs = startedAtEpochMs_;
	summary.durationSec = static_cast<int>((SteadyMs() - streamingSinceMs_) / 1000);
	summary.profileName = request_.profileName;
	if(statSamples_ > 0)
	{
		summary.avgLatencyMs = sumLatencyMs_ / statSamples_;
		summary.lossPct = sumLossPct_ / statSamples_;
		summary.avgBitrateMbps = sumBitrateMbps_ / statSamples_;
	}
	streamingSinceMs_ = 0;
	callbacks_.summary(request_.console.id, summary);
}

void XboxSession::OnEnded(uint64_t generation, const std::string &code, const std::string &message)
{
	if(!link_ || link_->generation != generation)
		return;
	const StreamPhase phase = phase_;
	LogFigures();
	Summarize();
	if(phase == StreamPhase::Ending || code.empty())
	{
		Finish();
		return;
	}
	Fail(code, message, true);
	link_.reset();
}

void XboxSession::Finish()
{
	const bool wasStreaming = phase_ == StreamPhase::Streaming;
	// (closed by the control thread already, unless its polite ending ran late)
	if(link_)
		link_->CloseMedia();
	ReleaseOutputs();
	previous_ = link_;
	link_.reset();
	SetPhase(StreamPhase::Idle);
	LogInfo("xbox", "Session ended");
	if(wasStreaming && callbacks_.streaming)
		callbacks_.streaming(false);
	Changed();
}

bool XboxSession::GoHome()
{
	if(phase_ != StreamPhase::Streaming)
		return false;
	input_->TapButton(PSR_BUTTON_PS, 150);
	return true;
}

bool XboxSession::KeyboardSetText(const std::string &text)
{
	if(!keyboardOpen_)
		return false;
	keyboardText_ = text;
	return true;
}

bool XboxSession::KeyboardAccept()
{
	if(!keyboardOpen_ || !link_)
		return false;
	std::string id;
	{
		std::lock_guard lock(link_->keyboardMutex);
		id = std::exchange(link_->keyboardTransaction, {});
	}
	keyboardOpen_ = false;
	if(!id.empty())
		SendText(link_->message,
				JsonDump({ { "type", "TransactionComplete" }, { "content", JsonDump({ { "Text", keyboardText_ } }) }, { "id", id }, { "cv", "" } }));
	keyboardText_.clear();
	Changed();
	return true;
}

bool XboxSession::KeyboardReject()
{
	if(!keyboardOpen_ || !link_)
		return false;
	std::string id;
	{
		std::lock_guard lock(link_->keyboardMutex);
		id = std::exchange(link_->keyboardTransaction, {});
	}
	keyboardOpen_ = false;
	keyboardText_.clear();
	if(!id.empty())
		SendText(link_->message, JsonDump({ { "type", "ReceiverCancel" }, { "content", "{}" }, { "id", id }, { "cv", "" } }));
	Changed();
	return true;
}

void XboxSession::Tick()
{
	if(!link_)
		return;
	const int64_t now = SteadyMs();
	if(phase_ == StreamPhase::Ending && endingSinceMs_ != 0 && now - endingSinceMs_ > 8000)
	{
		// The server did not answer the polite ending in time: the session is over anyway.
		Summarize();
		Finish();
		return;
	}
	if(phase_ != StreamPhase::Streaming)
		return;
	// What the picture says about itself, once the decoder has seen it.
	const VideoStreamInfo info = link_->decoder.Info();
	if(info.width > 0 && (!pushedHaveVideo_ || info.width != pushedVideo_.width || info.height != pushedVideo_.height || info.hardware != pushedVideo_.hardware))
	{
		pushedHaveVideo_ = true;
		pushedVideo_ = info;
		Changed();
	}
	if(now - lastStatsMs_ >= kStatsIntervalMs)
		EmitStats(now);
	// Now and then in the log: what a report of a problem will need.
	if(now - lastFiguresMs_ >= (lastFiguresMs_ == 0 ? 10000 : 60000) && now - streamingSinceMs_ >= 10000)
	{
		lastFiguresMs_ = now;
		LogFigures();
	}
}

void XboxSession::EmitStats(int64_t now)
{
	const double elapsedSec = std::max(0.05, static_cast<double>(now - lastStatsMs_) / 1000.0);
	lastStatsMs_ = now;
	const H264Receiver::Stats video = link_->videoRx ? link_->videoRx->GetStats() : H264Receiver::Stats{};
	const RenderStats render = renderer_->Stats();
	const uint64_t bytes = video.bytes + link_->audioBytes.load();
	const double bitrate = static_cast<double>(bytes - std::min(bytes, lastBytes_)) * 8.0 / elapsedSec / 1e6;
	lastBytes_ = bytes;
	const uint64_t expected = video.expected - std::min(video.expected, lastExpected_);
	const uint64_t lost = video.lost - std::min(video.lost, lastLost_);
	lastExpected_ = video.expected;
	lastLost_ = video.lost;
	const double lossPct = expected > 0 ? std::clamp(static_cast<double>(lost) * 100.0 / static_cast<double>(expected), 0.0, 100.0) : 0.0;
	double latencyMs = 0;
	std::shared_ptr<rtc::PeerConnection> pc;
	{
		std::lock_guard lock(link_->mutex);
		pc = link_->pc;
	}
	if(pc)
		if(const auto rtt = pc->rtt())
			latencyMs = static_cast<double>(rtt->count());
	const double jitterMs = video.jitterMs;

	double health = 100.0;
	health -= std::min(45.0, lossPct * 9.0);
	health -= std::min(25.0, std::max(0.0, jitterMs - 3.0) * 2.5);
	health -= std::min(20.0, std::max(0.0, latencyMs - 25.0) * 0.4);
	if(request_.fps > 0 && render.fps > 0.0 && now - streamingSinceMs_ > 3000)
		health -= std::min(30.0, std::max(0.0, 1.0 - render.fps / request_.fps - 0.04) * 100.0);
	health = std::clamp(health, 0.0, 100.0);
	const char *label = health >= 85.0 ? "excellent" : health >= 65.0 ? "good" : health >= 40.0 ? "unstable" : "poor";

	sumLatencyMs_ += latencyMs;
	sumLossPct_ += lossPct;
	sumBitrateMbps_ += bitrate;
	statSamples_++;
	if(health < 45.0)
	{
		if(badSinceMs_ == 0)
			badSinceMs_ = now;
		else if(!unstableReported_ && now - badSinceMs_ > 15000 && now - streamingSinceMs_ > 20000)
		{
			unstableReported_ = true;
			if(callbacks_.unstable)
				callbacks_.unstable();
		}
	}
	else if(health > 60.0)
		badSinceMs_ = 0;

	if(!callbacks_.stats)
		return;
	auto round1 = [](double value) { return std::round(value * 10.0) / 10.0; };
	callbacks_.stats({ { "fps", round1(render.fps) },
			{ "bitrateMbps", round1(bitrate) },
			{ "latencyMs", round1(latencyMs) },
			{ "jitterMs", round1(jitterMs) },
			{ "lossPct", std::round(lossPct * 100.0) / 100.0 },
			{ "framesLost", video.framesDropped },
			{ "framesDropped", render.framesDropped },
			{ "decodeMs", round1(link_->decoder.AverageDecodeMs()) },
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

// ------------------------------------------------------------------ control thread

namespace {
std::shared_ptr<rtc::PeerConnection> PeerOf(std::mutex &mutex, const std::shared_ptr<rtc::PeerConnection> &pc)
{
	std::lock_guard lock(mutex);
	return pc;
}
} // namespace

void XboxSession::ControlMain(std::shared_ptr<Link> link)
{
	auto pcOf = [](const std::shared_ptr<Link> &l) { return PeerOf(l->mutex, l->pc); };
	SetThreadDescription(GetCurrentThread(), L"Distalink Xbox session");
	const StreamRequest &request = link->request;
	const auto &target = request.xbox;
	const std::string os = target.osName;
	std::string base = target.baseUris.empty() ? std::string() : target.baseUris.front();
	std::string sessionPath;
	std::weak_ptr<Link> weak = link;

	auto gssv = [&](const std::string &method, const std::string &path, const std::string &body, int timeoutMs = 15000) {
		return XboxApi::Gssv(base, target.gsToken, method, path, body, os, timeoutMs);
	};
	auto describe = [](const HttpsResponse &r) { return r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error; };
	auto authFailure = [&](const HttpsResponse &r) {
		if(r.status == 401 || r.status == 403)
			link->End("xbox_auth", Tr("Les serveurs Xbox refusent la connexion : reconnecte ton compte Microsoft.",
										   "The Xbox servers refuse the connection: sign in to your Microsoft account again."));
		else
			link->End("network", std::string(Tr("Les serveurs Xbox ne répondent pas : ", "The Xbox servers do not answer: ")) + describe(r));
	};

	// ---- 1. wake the console from its standby
	if(target.wake && !target.webToken.empty() && !link->Halted())
	{
		std::string error;
		if(XboxApi::Command(target.webToken, target.serverId, "Power", "WakeUp", error))
			LogInfo("xbox", "Asked the console to wake up");
		else
			LogWarn("xbox", "The wake command failed: {}", error);
		link->Post([](XboxSession &self) {
			if(self.phase_ == StreamPhase::Waking)
			{
				self.SetPhase(StreamPhase::Connecting);
				self.Changed();
			}
		});
	}

	// ---- 2. a session on the streaming servers, provisioned for this console
	const int64_t provisionStart = SteadyMs();
	const int64_t wakeBudgetMs = target.wake ? std::max<int64_t>(request.wakeTimeoutSec, 20) * 1000 : 0;
	bool provisioned = false;
	while(!provisioned && !link->Halted())
	{
		const json play = { { "titleId", "" },
			{ "systemUpdateGroup", "" },
			{ "clientSessionId", "" },
			{ "settings",
					{ { "nanoVersion", "V3;WebrtcTransport.dll" },
							{ "enableOptionalDataCollection", false },
							{ "enableTextToSpeech", false },
							{ "highContrast", 0 },
							{ "locale", target.locale },
							{ "useIceConnection", false },
							{ "timezoneOffsetMinutes", TimezoneOffsetMinutes() },
							{ "sdkType", "web" },
							{ "osName", os } } },
			{ "serverId", target.serverId },
			{ "fallbackRegionNames", json::array() } };
		const HttpsResponse started = gssv("POST", "/v5/sessions/home/play", JsonDump(play));
		if(!started.Ok())
		{
			// Another region may hold this console (the reference clients try them all).
			auto next = std::find(target.baseUris.begin(), target.baseUris.end(), base);
			if(started.status == 404 && next != target.baseUris.end() && std::next(next) != target.baseUris.end())
			{
				base = *std::next(next);
				continue;
			}
			authFailure(started);
			break;
		}
		sessionPath = "/" + JsonString(json::parse(started.body, nullptr, false), "sessionPath");
		if(sessionPath.size() < 2)
		{
			link->End("network", Tr("Réponse inattendue des serveurs Xbox.", "Unexpected answer from the Xbox servers."));
			break;
		}
		LogInfo("xbox", "Session created on the streaming servers");

		bool retry = false;
		while(!link->Halted())
		{
			if(SteadyMs() - provisionStart > kProvisionTimeoutMs + wakeBudgetMs)
			{
				link->End("timeout", Tr("La console n'a pas répondu à temps.", "The console did not answer in time."));
				break;
			}
			const HttpsResponse state = gssv("GET", sessionPath + "/state", {});
			if(!state.Ok())
			{
				if(state.status == 404)
				{
					link->End("failed", Tr("La session a été refusée par les serveurs Xbox.", "The session was refused by the Xbox servers."));
					break;
				}
				// The account's token refused: asking again until the deadline would only
				// end as "the console did not answer".
				if(state.status == 401 || state.status == 403)
				{
					authFailure(state);
					break;
				}
				if(!link->Wait(1000))
					break;
				continue;
			}
			const json answer = json::parse(state.body, nullptr, false);
			const std::string value = JsonString(answer, "state");
			if(value == "Provisioned")
			{
				provisioned = true;
				break;
			}
			if(value == "ReadyToConnect")
			{
				// The server wants proof of the account once more (a short-lived token).
				std::string token, error;
				if(XboxAccount::TransferToken(target.refreshToken, token, error))
				{
					const HttpsResponse connected = gssv("POST", sessionPath + "/connect", JsonDump({ { "userToken", token } }));
					if(connected.status == 401 || connected.status == 403)
					{
						authFailure(connected);
						break;
					}
					if(!connected.Ok())
						LogWarn("xbox", "The streaming servers did not take the account's proof: {}", describe(connected));
				}
				else
					LogWarn("xbox", "The transfer token could not be obtained: {}", error);
			}
			else if(value == "Failed")
			{
				const json details = answer.value("errorDetails", json::object());
				const std::string code = JsonString(details, "code");
				const std::string message = JsonString(details, "message");
				LogWarn("xbox", "The session failed on the server: {} {}", code, message);
				// Still waking up: the console is not registered with Xbox Live yet.
				if(message.find("WaitingForServerToRegister") != std::string::npos)
				{
					if(target.wake && SteadyMs() - provisionStart < wakeBudgetMs)
					{
						retry = true;
						break;
					}
					link->End("xbox_offline",
							Tr("La console n'est pas joignable par les serveurs Xbox : vérifie qu'elle est allumée ou en mode Instantané, connectée à Internet, "
							   "et que « Autoriser la lecture à distance » est activé.",
									"The console cannot be reached by the Xbox servers: check that it is on or in Instant-on mode, connected to the Internet, "
									"and that \"Allow remote play\" is on."));
				}
				else
					link->End("failed", std::string(Tr("La console a refusé la session : ", "The console refused the session: ")) + (message.empty() ? code : message));
				break;
			}
			if(!link->Wait(1000))
				break;
		}
		if(retry)
		{
			gssv("DELETE", sessionPath, {});
			sessionPath.clear();
			if(!link->Wait(3000))
				break;
			continue;
		}
		break;
	}

	// ---- 3. the peer connection and its offer
	std::vector<std::pair<std::string, uint16_t>> consoleAddresses;
	if(provisioned && !link->Halted())
	{
		const HttpsResponse config = gssv("GET", sessionPath + "/configuration", {});
		if(config.Ok())
		{
			// (JsonValue: a body that is not an object, even with a success status, must
			// not throw out of this thread)
			const json details = JsonValue<json>(json::parse(config.body, nullptr, false), "serverDetails", json::object());
			for(const auto &[address, port] : { std::pair{ "ipAddress", "port" }, std::pair{ "ipV4Address", "ipV4Port" }, std::pair{ "ipV6Address", "ipV6Port" } })
			{
				const std::string ip = JsonString(details, address);
				const int value = JsonValue<int>(details, port, 0);
				if(!ip.empty())
				{
					if(value > 0)
						consoleAddresses.emplace_back(ip, static_cast<uint16_t>(value));
					consoleAddresses.emplace_back(ip, 9002);
				}
			}
		}
	}
	// (told to stop during that call: nothing more is built, as the application may
	// be closing and its renderer and sound going away)
	if(provisioned && !link->Halted())
	{
		rtc::Configuration config2;
		config2.iceServers.emplace_back("stun:stun.l.google.com:19302");
		config2.disableAutoNegotiation = true;
		auto pc = std::make_shared<rtc::PeerConnection>(config2);
		{
			std::lock_guard lock(link->mutex);
			link->pc = pc;
		}
		pc->onLocalDescription([weak](rtc::Description description) {
			if(auto l = weak.lock())
			{
				std::lock_guard lock(l->mutex);
				l->offer = std::string(description);
				l->wake.notify_all();
			}
		});
		pc->onLocalCandidate([weak](rtc::Candidate candidate) {
			if(auto l = weak.lock())
			{
				std::lock_guard lock(l->mutex);
				l->candidates.push_back(candidate.candidate());
			}
		});
		pc->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState state) {
			if(state != rtc::PeerConnection::GatheringState::Complete)
				return;
			if(auto l = weak.lock())
			{
				std::lock_guard lock(l->mutex);
				l->gathered = true;
				l->wake.notify_all();
			}
		});
		pc->onStateChange([weak](rtc::PeerConnection::State state) {
			auto l = weak.lock();
			if(!l)
				return;
			if(state == rtc::PeerConnection::State::Connected)
			{
				LogInfo("xbox", "Connected to the console");
				l->connected = true;
				l->wake.notify_all();
			}
			else if(state == rtc::PeerConnection::State::Disconnected)
			{
				// Often brief (the network changes its mind): the silence watch ends it if it lasts.
				// Closing the session on purpose passes through here too: nothing to say then.
				if(!l->stop.load())
					LogWarn("xbox", "The connection with the console is interrupted");
			}
			else if(state == rtc::PeerConnection::State::Failed)
			{
				if(!l->stop.load())
					l->End(l->live.load() ? "lost" : "connect",
							l->live.load() ? Tr("La connexion avec la console a été perdue.", "The connection with the console was lost.")
										   : Tr("La connexion directe avec la console n'a pas pu s'établir (réseau ou pare-feu).",
													 "The direct connection with the console could not be made (network or firewall)."));
			}
		});

		// The data channels first, as the reference client does, then the sound
		// (both ways, as a browser offers it) and the picture (received only).
		auto channel = [&](const char *label, const char *protocol) {
			rtc::DataChannelInit init;
			init.protocol = protocol;
			return pc->createDataChannel(label, init);
		};
		link->input = channel("input", "1.0");
		link->chat = channel("chat", "chatV1");
		link->control = channel("control", "controlV1");
		link->message = channel("message", "messageV1");

		rtc::Description::Audio audio("0", rtc::Description::Direction::SendRecv);
		audio.addOpusCodec(111, "minptime=10;useinbandfec=1;stereo=1;sprop-stereo=1");
		audio.addSSRC(link->ourAudioSsrc, "distalink", "distalink", "distalink-audio");
		link->audio = pc->addTrack(audio);
		rtc::Description::Video video("1", rtc::Description::Direction::RecvOnly);
		// What a browser offers, in the order the reference clients prefer: Main, then
		// Constrained Baseline, then Baseline; each with its retransmission stream.
		video.addH264Codec(102, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=4d001f");
		video.addRtxCodec(103, 102, 90000);
		video.addH264Codec(106, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f");
		video.addRtxCodec(107, 106, 90000);
		video.addH264Codec(108, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f");
		video.addRtxCodec(109, 108, 90000);
		if(request.bitrateKbps > 0)
			video.setBitrate(request.bitrateKbps);
		link->video = pc->addTrack(video);

		// ---- the picture: RTP to access units to the decoder
		const bool hardware = request.hardwareDecode;
		Renderer *renderer = link->renderer;
		// (not once halted: the graphics device may be being rebuilt, and CloseMedia
		// may already have run)
		if(!link->Halted() && !link->decoder.Open(false, hardware, link->device, [renderer](AVFrame *frame) { renderer->SubmitFrame(frame); }))
			link->End("decoder", Tr("Le décodeur vidéo n'a pas pu démarrer.", "The video decoder could not start."));
		link->videoRx = std::make_unique<H264Receiver>(H264Receiver::Callbacks{
				[weak](const uint8_t *data, size_t size, uint32_t timestamp, int64_t arrivalMs, bool) {
					auto l = weak.lock();
					// (a session being stopped shows nothing more: the renderer may already
					// be the next session's)
					if(!l || l->Halted())
						return;
					const int64_t submitted = SteadyMs();
					// (the stream's clock says how many sixtieths of a second went by since the
					// last picture: those between were lost, or the game made none)
					const uint32_t ticks = timestamp - l->pictureTimestamp.exchange(timestamp);
					const bool follows = l->pictureSeen.exchange(true) && ticks < 90000u * 5;
					l->decoder.Submit(data, size, follows ? static_cast<int>((ticks + 750u) / 1500u) - 1 : 0);
					if(l->decoder.TakeKeyframeRequest())
						l->videoRx->RequestKeyframe(SteadyMs());
					const int64_t done = SteadyMs();
					std::lock_guard lock(l->inputMutex);
					if(l->timings.size() < 32)
						l->timings.push_back({ timestamp, static_cast<uint32_t>(arrivalMs - l->startMs), static_cast<uint32_t>(submitted - l->startMs),
								static_cast<uint32_t>(done - l->startMs), static_cast<uint32_t>(done - l->startMs) });
				},
				[weak](uint32_t ssrc, const std::vector<uint16_t> &missing) {
					if(auto l = weak.lock())
					{
						const auto packet = rtp::Nack(l->ourVideoSsrc, ssrc, missing);
						try
						{
							l->video->send(reinterpret_cast<const std::byte *>(packet.data()), packet.size());
						}
						catch(const std::exception &)
						{
						}
					}
				},
				[weak](uint32_t ssrc) {
					auto l = weak.lock();
					if(!l)
						return;
					// Both ways a console understands: RTCP, and its own control message.
					const auto packet = rtp::Pli(l->ourVideoSsrc, ssrc);
					try
					{
						l->video->send(reinterpret_cast<const std::byte *>(packet.data()), packet.size());
					}
					catch(const std::exception &)
					{
					}
					SendText(l->control, JsonDump({ { "message", "videoKeyframeRequested" }, { "ifrRequested", true } }));
				} });
		link->video->onMessage([weak](rtc::message_variant message) {
			auto l = weak.lock();
			if(!l || !std::holds_alternative<rtc::binary>(message))
				return;
			const auto &bytes = std::get<rtc::binary>(message);
			const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
			const int64_t now = SteadyMs();
			if(rtp::IsRtcp(data, bytes.size()))
			{
				uint32_t ssrc = 0;
				const uint32_t ntp = rtp::SenderReportNtpMiddle(data, bytes.size(), ssrc);
				if(ntp != 0)
				{
					l->lastSr = ntp;
					l->lastSrAtMs = now;
					l->videoSsrc = ssrc;
				}
				return;
			}
			l->lastMediaMs = now;
			l->videoRx->Push(data, bytes.size(), now);
		});

		// ---- the sound
		AudioOutput *audioOut = link->audioOut;
		link->audioRx = std::make_unique<OpusReceiver>([weak, audioOut](const int16_t *pcm, size_t frames, int channels, int rate) {
			auto l = weak.lock();
			if(!l)
				return;
			// (nor plays anything: the sound may already be the next session's)
			std::lock_guard sink(l->audioSinkMutex);
			if(l->request.disableAudio || l->Halted())
				return;
			if(!l->audioOpen.exchange(true))
				audioOut->Open(static_cast<uint32_t>(channels), static_cast<uint32_t>(rate));
			audioOut->Push(pcm, frames);
		});
		link->audio->onMessage([weak](rtc::message_variant message) {
			auto l = weak.lock();
			if(!l || !std::holds_alternative<rtc::binary>(message))
				return;
			const auto &bytes = std::get<rtc::binary>(message);
			const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
			if(rtp::IsRtcp(data, bytes.size()))
				return;
			RtpPacket packet;
			if(rtp::Parse(data, bytes.size(), packet))
				l->audioSsrc = packet.ssrc;
			l->audioBytes += bytes.size();
			l->lastMediaMs = SteadyMs();
			l->audioRx->Push(data, bytes.size());
		});

		// ---- the data channels' protocols
		link->message->onOpen([weak] {
			if(auto l = weak.lock())
				SendText(l->message, JsonDump({ { "type", "Handshake" }, { "version", "messageV1" }, { "id", XboxApi::NewUuid() }, { "cv", "" } }));
		});
		// (opened after the handshake: their first messages go out then)
		link->control->onOpen([weak] {
			if(auto l = weak.lock())
				l->GreetControl();
		});
		link->input->onOpen([weak] {
			if(auto l = weak.lock())
				l->GreetInput();
		});
		link->message->onMessage([weak](rtc::message_variant data) {
			auto l = weak.lock();
			if(!l)
				return;
			const json message = json::parse(MessageText(data), nullptr, false);
			const std::string type = JsonString(message, "type");
			if(type == "HandshakeAck")
			{
				if(l->handshaken.exchange(true))
					return;
				LogInfo("xbox", "Handshake done");
				// (each goes out now if its channel is open, else when it opens)
				l->GreetControl();
				l->GreetInput();
				// 10: the console hands its on-screen keyboard to this PC.
				const json systemUis = l->request.xbox.keyboard ? json::array({ 10 }) : json::array();
				SendText(l->message, MessageEnvelope("/streaming/systemUi/configuration", { { "version", json::array({ 0, 1, 0 }) }, { "systemUis", systemUis } }));
				SendText(l->message, MessageEnvelope("/streaming/properties/clientappinstallidchanged", { { "clientAppInstallId", XboxApi::NewUuid() } }));
				SendText(l->message, MessageEnvelope("/streaming/characteristics/orientationchanged", { { "orientation", 0 } }));
				SendText(l->message, MessageEnvelope("/streaming/characteristics/touchinputenabledchanged", { { "touchInputEnabled", false } }));
				SendText(l->message, MessageEnvelope("/streaming/characteristics/clientdevicecapabilities", json::object()));
				const bool hd = l->request.xbox.osName != "android";
				const int w = hd ? 1920 : 1280;
				const int h = hd ? 1080 : 720;
				SendText(l->message, MessageEnvelope("/streaming/characteristics/dimensionschanged",
											 { { "horizontal", w }, { "vertical", h }, { "preferredWidth", w }, { "preferredHeight", h }, { "safeAreaLeft", 0 },
													 { "safeAreaTop", 0 }, { "safeAreaRight", w }, { "safeAreaBottom", h }, { "supportsCustomResolution", true } }));
				{
					std::lock_guard lock(l->mutex);
					l->live = true;
				}
				l->wake.notify_all();
				l->Post([gen = l->generation](XboxSession &self) { self.OnLive(gen); });
				return;
			}
			const std::string target = JsonString(message, "target");
			const std::string id = JsonString(message, "id");
			if(target == "/streaming/sessionLifetimeManagement/serverInitiatedDisconnect")
			{
				const json content = json::parse(JsonString(message, "content"), nullptr, false);
				const std::string reason = JsonString(content, "reason");
				if(type == "TransactionStart")
					SendText(l->message, JsonDump({ { "type", "TransactionComplete" }, { "content", "" }, { "id", id }, { "cv", "" } }));
				if(reason == "WarningForBeingIdle")
				{
					LogInfo("xbox", "The console warns about idleness: keeping the session alive");
					// (the keep-alive loop sends one at its next turn, within a second)
					l->keepaliveNow = true;
					return;
				}
				LogInfo("xbox", "The console ends the session ({})", reason);
				l->End("console", Tr("La console a mis fin à la session.", "The console ended the session."));
				return;
			}
			if(target == "/streaming/systemUi/messages/ShowVirtualKeyboard" && type == "TransactionStart")
			{
				const json content = json::parse(JsonString(message, "content"), nullptr, false);
				const std::string text = JsonString(content, "DefaultText");
				{
					std::lock_guard lock(l->keyboardMutex);
					l->keyboardTransaction = id;
				}
				l->Post([text](XboxSession &self) {
					self.keyboardOpen_ = true;
					self.keyboardText_ = text;
					self.Changed();
				});
				return;
			}
			// Anything else asking for an answer: not handled here, as the reference clients say.
			if(type == "TransactionStart")
				SendText(l->message, JsonDump({ { "type", "Unhandled" }, { "id", id }, { "target", target }, { "cv", "" } }));
		});
		link->input->onMessage([weak](rtc::message_variant data) {
			auto l = weak.lock();
			if(!l || !std::holds_alternative<rtc::binary>(data))
				return;
			const auto &bytes = std::get<rtc::binary>(data);
			XboxRumble rumble;
			if(!ParseXboxRumble(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size(), rumble) || rumble.pad != 0)
				return;
			if(!l->rumbleLogged.exchange(true))
				LogInfo("xbox", "First rumble from the console ({}% / {}%, {} ms)", rumble.left, rumble.right, rumble.durationMs);
			std::lock_guard lock(l->rumbleMutex);
			l->rumble = rumble;
			l->rumbleRepeats = rumble.repeat;
			l->rumbleNextAtMs = SteadyMs();
		});

		// (the network library throws when it cannot start its transport, e.g. no
		// socket available: the session ends with the message below, not the program)
		try
		{
			pc->setLocalDescription(rtc::Description::Type::Offer);
		}
		catch(const std::exception &e)
		{
			LogWarn("xbox", "The offer could not be made: {}", e.what());
			link->End("failed", Tr("La connexion n'a pas pu être préparée.", "The connection could not be prepared."));
		}
		{
			std::unique_lock lock(link->mutex);
			link->wake.wait_for(lock, std::chrono::seconds(5), [&] { return !link->offer.empty() || link->Halted(); });
		}
		if(link->offer.empty() && !link->Halted())
			link->End("failed", Tr("La connexion n'a pas pu être préparée.", "The connection could not be prepared."));
	}

	// ---- 4. offer and answer, then the network candidates both ways
	bool exchanged = false;
	if(provisioned && !link->Halted())
	{
		const json offer = { { "messageType", "offer" },
			{ "sdp", link->offer },
			{ "configuration",
					{ { "chatConfiguration",
							  { { "bytesPerSample", 2 },
									  { "expectedClipDurationMs", 20 },
									  { "format", { { "codec", "opus" }, { "container", "webm" } } },
									  { "numChannels", 1 },
									  { "sampleFrequencyHz", 24000 } } },
							{ "chat", { { "minVersion", 1 }, { "maxVersion", 1 } } },
							{ "control", { { "minVersion", 1 }, { "maxVersion", 3 } } },
							{ "input", { { "minVersion", 1 }, { "maxVersion", 8 } } },
							{ "message", { { "minVersion", 1 }, { "maxVersion", 1 } } } } } };
		const HttpsResponse posted = gssv("POST", sessionPath + "/sdp", JsonDump(offer));
		if(!posted.Ok())
			authFailure(posted);
		std::string answerSdp;
		const int64_t askedAt = SteadyMs();
		while(!link->Halted() && answerSdp.empty())
		{
			const HttpsResponse got = gssv("GET", sessionPath + "/sdp", {});
			if(got.status == 200 && !got.body.empty())
			{
				const json body = json::parse(got.body, nullptr, false);
				const json exchange = json::parse(JsonString(body, "exchangeResponse"), nullptr, false);
				answerSdp = JsonString(exchange, "sdp");
				if(answerSdp.empty())
				{
					link->End("failed", Tr("La console n'a pas accepté la connexion.", "The console did not accept the connection."));
					break;
				}
			}
			else if(!got.error.empty() || (got.status != 204 && got.status != 200))
			{
				authFailure(got);
				break;
			}
			if(SteadyMs() - askedAt > kAnswerTimeoutMs)
			{
				link->End("timeout", Tr("La console n'a pas répondu à temps.", "The console did not answer in time."));
				break;
			}
			if(answerSdp.empty() && !link->Wait(500))
				break;
		}
		if(!answerSdp.empty() && !link->Halted())
		{
			std::set<int> h264, opus;
			std::map<int, int> rtx;
			PayloadTypes(answerSdp, "video", "H264", h264, &rtx);
			PayloadTypes(answerSdp, "audio", "opus", opus, nullptr);
			link->videoRx->Configure(h264, rtx);
			link->audioRx->Configure(opus, 2);
			try
			{
				pcOf(link)->setRemoteDescription(rtc::Description(answerSdp, rtc::Description::Type::Answer));
			}
			catch(const std::exception &e)
			{
				LogWarn("xbox", "The console's answer cannot be used: {}", e.what());
				link->End("failed", Tr("La réponse de la console n'est pas compatible.", "The console's answer is not compatible."));
			}

			// Our candidates, all at once (no trickle), once gathered.
			{
				std::unique_lock lock(link->mutex);
				link->wake.wait_for(lock, std::chrono::seconds(4), [&] { return link->gathered || link->Halted(); });
			}
			json ours = json::array();
			{
				std::lock_guard lock(link->mutex);
				for(const std::string &candidate : link->candidates)
					ours.push_back({ { "candidate", candidate }, { "sdpMLineIndex", 0 }, { "sdpMid", "0" } });
			}
			if(!link->Halted())
			{
				const HttpsResponse sent = gssv("POST", sessionPath + "/ice", JsonDump({ { "messageType", "iceCandidate" }, { "candidate", ours } }));
				if(!sent.Ok())
					authFailure(sent);
			}
			const int64_t iceAt = SteadyMs();
			while(!link->Halted())
			{
				const HttpsResponse got = gssv("GET", sessionPath + "/ice", {});
				if(got.status == 200 && !got.body.empty())
				{
					const json exchange = json::parse(JsonString(json::parse(got.body, nullptr, false), "exchangeResponse"), nullptr, false);
					if(exchange.is_array())
					{
						int added = 0;
						auto add = [&](const std::string &line, const std::string &mid) {
							try
							{
								pcOf(link)->addRemoteCandidate(rtc::Candidate(line, mid));
								added++;
							}
							catch(const std::exception &e)
							{
								LogInfo("xbox", "Candidate skipped: {}", e.what());
							}
						};
						for(const json &entry : exchange)
						{
							const std::string line = CandidateLine(JsonString(entry, "candidate"));
							if(line.empty() || line.find("end-of-candidates") != std::string::npos)
								continue;
							std::string mid = entry.contains("sdpMid") && entry["sdpMid"].is_string() ? entry["sdpMid"].get<std::string>() : "0";
							// Through the internet the console is often only reachable at the
							// public address its Teredo address carries.
							std::istringstream fields(line);
							std::vector<std::string> parts{ std::istream_iterator<std::string>(fields), std::istream_iterator<std::string>() };
							std::string ipv4;
							uint16_t port = 0;
							if(parts.size() > 5 && TeredoEndpoint(parts[4], ipv4, port))
							{
								add(std::format("candidate:10 1 UDP 1 {} 9002 typ host", ipv4), mid);
								add(std::format("candidate:11 1 UDP 1 {} {} typ host", ipv4, port), mid);
							}
							add(line, mid);
						}
						int extra = 20;
						for(const auto &[ip, port] : consoleAddresses)
							add(std::format("candidate:{} 1 UDP 1 {} {} typ host", extra++, ip, port), "0");
						LogInfo("xbox", "{} network candidates from the console", added);
						exchanged = true;
						break;
					}
				}
				else if(!got.error.empty() || (got.status != 204 && got.status != 200))
				{
					authFailure(got);
					break;
				}
				if(SteadyMs() - iceAt > kAnswerTimeoutMs)
				{
					link->End("timeout", Tr("La console n'a pas répondu à temps.", "The console did not answer in time."));
					break;
				}
				if(!link->Wait(500))
					break;
			}
		}
	}

	// ---- 5. connected, handshake, then the session lives
	if(exchanged && !link->Halted())
	{
		std::unique_lock lock(link->mutex);
		const bool up = link->wake.wait_for(lock, std::chrono::milliseconds(kConnectTimeoutMs), [&] { return link->live.load() || link->Halted(); });
		if(!up && !link->Halted())
		{
			lock.unlock();
			link->End("connect", Tr("La connexion directe avec la console n'a pas pu s'établir (réseau ou pare-feu).",
										 "The direct connection with the console could not be made (network or firewall)."));
		}
	}
	if(link->live.load() && !link->Halted())
	{
		// The pump: controls heartbeat, frame timings, rumble, receiver reports, loss timers.
		link->pump = std::thread([weak, input = link->inputHub, bitrate = request.bitrateKbps] {
			SetThreadDescription(GetCurrentThread(), L"Distalink Xbox pump");
			int64_t lastReport = 0;
			// (the receiver reports: what was lost since the previous one)
			uint64_t reportedExpected = 0;
			uint64_t reportedLost = 0;
			// (the picture watch: when the decoder last delivered a new picture)
			uint64_t decodedSeen = 0;
			int64_t pictureAtMs = SteadyMs();
			int64_t nudgedAtMs = 0;
			while(true)
			{
				auto l = weak.lock();
				if(!l || l->Halted())
				{
					// A vibration in progress stops with the session: the motors would
					// otherwise only stop once the servers have been told, seconds later.
					if(l)
					{
						std::lock_guard lock(l->rumbleMutex);
						if(l->rumbling)
						{
							input->Rumble(0, 0);
							l->rumbling = false;
						}
					}
					break;
				}
				const int64_t now = SteadyMs();
				l->videoRx->Tick(now);
				bool heartbeat = false;
				{
					std::lock_guard lock(l->inputMutex);
					heartbeat = now - l->lastInputMs >= kInputHeartbeatMs || l->timings.size() >= 5;
				}
				if(heartbeat)
					l->SendInput();
				{
					std::lock_guard lock(l->rumbleMutex);
					if(l->rumbleNextAtMs != 0 && now >= l->rumbleNextAtMs)
					{
						input->Rumble(static_cast<uint8_t>(l->rumble.left * 255 / 100), static_cast<uint8_t>(l->rumble.right * 255 / 100));
						l->rumbling = true;
						l->rumbleOffAtMs = now + std::max<int>(l->rumble.durationMs, 1);
						l->rumbleNextAtMs = l->rumbleRepeats-- > 0 ? now + l->rumble.durationMs + l->rumble.delayMs : 0;
					}
					if(l->rumbling && now >= l->rumbleOffAtMs)
					{
						input->Rumble(0, 0);
						l->rumbling = false;
					}
				}
				if(now - lastReport >= kReportEveryMs)
				{
					lastReport = now;
					const H264Receiver::Stats stats = l->videoRx->GetStats();
					const uint32_t video = stats.ssrc;
					if(video != 0)
					{
						const int64_t srAt = l->lastSrAtMs.load();
						const uint32_t dlsr = srAt ? static_cast<uint32_t>((now - srAt) * 65536 / 1000) : 0;
						// The share lost since the previous report, in 256ths (RFC 3550 A.3): a
						// sender that adapts its rate to the reports has to see the losses.
						const uint64_t expectedDelta = stats.expected - std::min(stats.expected, reportedExpected);
						const uint64_t lostDelta = stats.lost - std::min(stats.lost, reportedLost);
						reportedExpected = stats.expected;
						reportedLost = stats.lost;
						const uint8_t fractionLost = expectedDelta > 0 ? static_cast<uint8_t>(std::min<uint64_t>(255, lostDelta * 256 / expectedDelta)) : 0;
						// (the cumulative count is a signed 24-bit field)
						std::vector<uint8_t> packet = rtp::ReceiverReport(l->ourVideoSsrc, video, fractionLost,
								static_cast<uint32_t>(std::min<uint64_t>(stats.lost, 0x7FFFFF)), stats.highestSequence,
								static_cast<uint32_t>(stats.jitterMs * 90.0), l->lastSr.load(), dlsr);
						const uint64_t bps = bitrate > 0 ? static_cast<uint64_t>(bitrate) * 1000 : kDefaultRembBps;
						const std::vector<uint8_t> remb = rtp::Remb(l->ourVideoSsrc, video, bps);
						packet.insert(packet.end(), remb.begin(), remb.end());
						try
						{
							l->video->send(reinterpret_cast<const std::byte *>(packet.data()), packet.size());
						}
						catch(const std::exception &)
						{
						}
					}
					// Nothing at all from the console for a while: the link is gone.
					const int64_t lastMedia = l->lastMediaMs.load();
					if(lastMedia != 0 && now - lastMedia > kSilenceTimeoutMs)
						l->End("lost", Tr("La console n'envoie plus rien : la connexion a été perdue.", "The console sends nothing any more: the connection was lost."));
					// No new picture (none at all yet, packets that never make one, or the
					// sound alone still coming): a keyframe is asked for now and then, and
					// after a long while the session ends instead of staying on a black screen.
					const uint64_t decoded = l->decoder.DecodedFrames();
					if(decoded != decodedSeen)
					{
						decodedSeen = decoded;
						pictureAtMs = now;
					}
					else if(!l->request.disableVideo && now - pictureAtMs > kNoPictureTimeoutMs)
						l->End("lost", Tr("La console n'envoie pas d'image : la session a été arrêtée.", "The console sends no picture: the session was stopped."));
					else if(!l->request.disableVideo && now - pictureAtMs > kPictureNudgeMs && now - nudgedAtMs > kPictureNudgeMs)
					{
						nudgedAtMs = now;
						l->videoRx->RequestKeyframe(now);
					}
				}
				l.reset();
				Sleep(4);
			}
		});

		// Keep-alive, until the end.
		int64_t lastKeepalive = SteadyMs();
		while(!link->Halted())
		{
			link->Wait(1000);
			if(link->Halted())
				break;
			// (at once when the console warned that the player is idle)
			const bool asked = link->keepaliveNow.exchange(false);
			if(asked || SteadyMs() - lastKeepalive >= kKeepaliveMs)
			{
				lastKeepalive = SteadyMs();
				const HttpsResponse alive = gssv("POST", sessionPath + "/keepalive", "{}");
				if(alive.status == 404)
					link->End("console", Tr("La session a pris fin sur les serveurs Xbox.", "The session ended on the Xbox servers."));
				// (anything else refused is at least said: the session's token may have run out)
				else if(!alive.Ok())
					LogWarn("xbox", "The keep-alive was not accepted: {}", describe(alive));
			}
		}
	}

	// ---- 6. the end: all closed, the server told, the console put to sleep if asked
	if(link->pump.joinable())
		link->pump.join();
	// (before the calls below, which can take seconds: nothing of this session may
	// reach the renderer or the sound meanwhile, they may be the next session's)
	link->CloseMedia();
	if(!sessionPath.empty())
		gssv("DELETE", sessionPath, {}, 5000);
	if(link->sleepConsole.load() && !target.webToken.empty())
	{
		std::string error;
		if(!XboxApi::Command(target.webToken, target.serverId, "Power", "TurnOff", error))
			LogWarn("xbox", "The turn-off command failed: {}", error);
	}
	std::string code, message;
	{
		std::lock_guard lock(link->mutex);
		code = link->stop.load() ? std::string() : link->endCode;
		message = link->endMessage;
	}
	link->finished = true;
	const uint64_t generation = link->generation;
	link->Post([generation, code, message](XboxSession &self) { self.OnEnded(generation, code, message); });
}

} // namespace psr
