#pragma once

#include "app/ConsoleStore.h"
#include "psr_core.h"
#include "stream/VideoDecoder.h"
#include "util/Json.h"
#include "util/Worker.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace psr {

class AudioOutput;
class D3DDevice;
class InputHub;
class Renderer;

enum class StreamPhase { Idle, Waking, Connecting, Pin, Streaming, Reconnecting, Ending, Error };
const char *StreamPhaseName(StreamPhase phase);

/// Everything needed to run one stream, resolved from the console, the profile
/// and the settings at the moment the user asked for it.
struct StreamRequest
{
	ConsoleEntry console;
	std::string profileId;
	std::string profileName;

	int width = 1920;
	int height = 1080;
	int fps = 60;
	int bitrateKbps = 15000;
	int codec = PSR_CODEC_H265;
	/// PS5: what is asked apart from the codec (PSR_RANGE_*, 0 = what the codec
	/// says), and the streaming type sent in place of the codec's (0 = the codec's).
	int dynamicRange = PSR_RANGE_FROM_CODEC;
	int streamingType = 0;
	/// The HDR10 picture is asked for its 10 bits per colour alone ("image.outputDepth"):
	/// a PS5 sends 10 bits only inside it. It is shown as SDR, as the SDR stream would be.
	bool tenBitSdr = false;
	bool dualsense = true;
	bool idrOnFecFailure = true;
	double packetLossMax = 0.05;
	bool hardwareDecode = true;
	/// A resolution the console is not known to support.
	bool experimental = false;
	/// The console is asked not to send the sound / the picture at all.
	bool disableAudio = false;
	bool disableVideo = false;
	/// Text is typed on this PC: the console announces its text fields instead of
	/// showing its own keyboard.
	bool consoleKeyboard = false;

	bool wakeOnConnect = true;
	int wakeTimeoutSec = 30;
	bool autoReconnect = true;
	int reconnectAttempts = 5;
	/// Discovery saw the console ready a moment ago: skip the probe.
	bool knownReady = false;

	// Internet play through PSN
	bool internet = false;
	std::string psnToken;
	std::array<uint8_t, 8> accountId{};
	std::array<uint8_t, 32> deviceUid{};
	bool portGuessing = false;
	int portGuessCount = 75;
	int portGuessSockets = 250;

	// Xbox remote play ("xHome"): the console is reached through Microsoft's
	// streaming servers, with the account's tokens.
	bool isXbox = false;
	struct XboxTarget
	{
		std::string serverId;
		/// The streaming servers' region hosts, the default one first.
		std::vector<std::string> baseUris;
		std::string gsToken;
		/// "XBL3.0 x=...;..." for Xbox Live's commands (wake, turn off).
		std::string webToken;
		/// For the transfer token a server may ask for (state ReadyToConnect).
		std::string refreshToken;
		/// "windows": 1080p, "android": 720p.
		std::string osName = "windows";
		/// The console was in standby: wake it first.
		bool wake = false;
		std::string locale = "en-US";
		/// The console's text fields are typed on this PC (its own keyboard is not shown).
		bool keyboard = false;
	} xbox;

	// A capture card of this PC: whatever is plugged into it (see CaptureSession).
	bool isCapture = false;
	CaptureOptions capture;
	std::vector<std::string> otherCards; // (those the user added besides this one)
};

/// What the interface shows about the stream (see StreamState in contract.d.ts).
struct StreamSnapshot
{
	StreamPhase phase = StreamPhase::Idle;
	std::string consoleId;
	std::string profileId;
	int64_t startedAtMs = 0;
	std::string errorCode;
	std::string errorMessage;
	bool errorCanRetry = false;
	bool pinIncorrect = false;
	bool haveVideo = false;
	VideoStreamInfo video;
	int fps = 0;
	bool keyboardOpen = false;
	std::string keyboardText;
	bool internet = false;
	int reconnectAttempt = 0;
	int reconnectAttempts = 0;
	/// What this session carries (see StreamRequest::disableAudio / disableVideo).
	bool carriesAudio = true;
	bool carriesVideo = true;
	/// What was asked of the console (it may well send less): kb/s, 0 when unknown.
	int requestedBitrateKbps = 0;
	/// A capture card: how its pictures come ("NV12", "MJPEG"). Empty for a stream.
	std::string cardPixels;
};

/// What the application asks of a stream, whatever the console: a PlayStation
/// through Remote Play (StreamSession), an Xbox through its streaming servers
/// (XboxSession), or anything plugged into a capture card (CaptureSession).
/// Main thread only.
class RemoteSession
{
public:
	struct Callbacks
	{
		/// Something in Snapshot() changed.
		std::function<void()> changed;
		/// About four times per second while streaming (StreamStats in the contract).
		std::function<void(const json &stats)> stats;
		std::function<void(const char *level, const std::string &message)> toast;
		/// A session that reached the streaming phase has ended.
		std::function<void(const std::string &consoleId, const SessionSummary &summary)> summary;
		/// The picture and the controls are live (true) or stopped (false).
		std::function<void(bool streaming)> streaming;
		/// The network has been bad for a while (at most once per session).
		std::function<void()> unstable;
		std::function<void(const std::string &consoleId, const std::string &nickname)> nickname;
		/// The PlayStation Network token to use for an attempt through PSN, or empty
		/// when none is valid right now (the one of the request is then used). Asked
		/// before every attempt: a session can outlive the token it started with.
		std::function<std::string()> psnToken;
	};

	virtual ~RemoteSession() = default;

	virtual void SetCallbacks(Callbacks callbacks) = 0;
	virtual void Start(StreamRequest request) = 0;
	/// sleepConsole: put the console in rest mode before leaving.
	virtual void Stop(bool sleepConsole) = 0;
	/// Drops the session at once, without the polite ending (the display is being rebuilt).
	virtual void Abort() = 0;
	/// Ends everything and waits for it. Application exit.
	virtual void Shutdown() = 0;
	/// About ten times per second.
	virtual void Tick() = 0;
	/// Leaves the error phase (the user dismissed the message).
	virtual void ClearError() = 0;
	/// What discovery currently says about a console.
	virtual void OnConsoleStatus(const std::string &consoleId, ConsoleStatus status) = 0;
	virtual void SendPin(const std::string &pin) = 0;
	virtual bool GoHome() = 0;
	virtual bool KeyboardSetText(const std::string &text) = 0;
	virtual bool KeyboardAccept() = 0;
	virtual bool KeyboardReject() = 0;

	virtual StreamPhase Phase() const = 0;
	/// A session is running or being established.
	bool Active() const { return Phase() != StreamPhase::Idle && Phase() != StreamPhase::Error; }
	bool Streaming() const { return Phase() == StreamPhase::Streaming; }
	virtual const StreamRequest &Request() const = 0;
	virtual StreamSnapshot Snapshot() const = 0;
};

/// Runs a Remote Play session from the first packet to the last: probing and
/// waking the console, connecting (with the retries a console needs right
/// after waking), feeding the decoder, the sound and the controller feedback,
/// watching the connection and reconnecting when it drops.
///
/// Public methods: main thread only. The protocol's callbacks arrive on its own
/// threads; anything that changes state is handed over to the main thread.
class StreamSession final : public RemoteSession
{
public:
	using Callbacks = RemoteSession::Callbacks;

	StreamSession(D3DDevice *device, Renderer *renderer, AudioOutput *audio, InputHub *input);
	~StreamSession() override;
	StreamSession(const StreamSession &) = delete;
	StreamSession &operator=(const StreamSession &) = delete;

	void SetCallbacks(Callbacks callbacks) override { callbacks_ = std::move(callbacks); }
	/// Diagnostic aid (--record-stream): the video of every session is also
	/// written to `folder` as it comes from the console, one file per connection,
	/// `maxBytes` at most each. Such a file is what the test playback reads
	/// (--play): a defect seen in a game can then be looked at again, picture by
	/// picture, without the console. Call before the first Start.
	void SetRecording(std::filesystem::path folder, uint64_t maxBytes);

	void Start(StreamRequest request) override;
	void Stop(bool sleepConsole) override;
	void Abort() override;
	void Shutdown() override;
	void Tick() override;
	void ClearError() override;
	void OnConsoleStatus(const std::string &consoleId, ConsoleStatus status) override;

	void SendPin(const std::string &pin) override;
	bool GoHome() override;
	bool KeyboardSetText(const std::string &text) override;
	bool KeyboardAccept() override;
	bool KeyboardReject() override;

	StreamPhase Phase() const override { return phase_; }
	const StreamRequest &Request() const override { return request_; }
	StreamSnapshot Snapshot() const override;

private:
	struct Attempt;
	struct Probe;
	struct CoreEvent;

	static int32_t PSR_CALL VideoCallback(const uint8_t *buffer, size_t size, int32_t framesLost, int32_t frameRecovered, void *user);
	static void PSR_CALL AudioFormatCallback(uint32_t channels, uint32_t rate, void *user);
	static void PSR_CALL AudioCallback(const int16_t *pcm, size_t frames, void *user);
	static void PSR_CALL HapticsCallback(const uint8_t *buffer, size_t size, void *user);
	static void PSR_CALL EventCallback(const psr_event *event, void *user);
	static void PSR_CALL ProbeCallback(const psr_host_info *hosts, size_t count, void *user);

	void BeginProbe();
	void StopProbe();
	void TickWaking(int64_t now);
	void BeginConnect();
	void BeginAttempt();
	void ReleaseSessionAsync();
	void StopSessionAsync();
	void CancelPsnNegotiation();
	void RequestStop();
	void OnCoreEvent(uint64_t generation, const CoreEvent &event);
	/// error: what psr_session_create / psr_session_psn_connect / psr_session_start returned.
	void OnAttemptFailed(uint64_t generation, int error);
	/// The state the probe of this waking phase last reported (see probeAnswer_).
	int ProbeState() const;
	void OnConnected();
	void HandleEnd(int reason, bool isError, const std::string &detail);
	void ScheduleRetry(int delayMs);
	void Fail(const std::string &code, const std::string &message, bool canRetry);
	/// notify false: the caller announces the new state itself, in one go.
	void Finish(bool notify = true);
	void Cleanup();
	void LeaveStreaming();
	void TickStreaming(int64_t now);
	void EmitStats(int64_t now);
	void SetPhase(StreamPhase phase);
	void Changed();
	template <typename Function>
	bool WithSession(Function &&function);

	D3DDevice *device_;
	Renderer *renderer_;
	AudioOutput *audio_;
	InputHub *input_;
	Callbacks callbacks_;
	VideoDecoder decoder_;
	Worker worker_{ L"Distalink session" };
	/// Probing and waking the console. Not on worker_: ending a session there can
	/// wait many seconds for the library (it keeps a lock through its link test),
	/// and a new start would get no probe answer and no wake-up meanwhile.
	Worker probeWorker_{ L"Distalink console probe" };

	// ---- main thread
	StreamRequest request_;
	StreamPhase phase_ = StreamPhase::Idle;
	uint64_t generation_ = 0;
	std::string errorCode_;
	std::string errorMessage_;
	bool errorCanRetry_ = false;
	bool pinIncorrect_ = false;
	bool keyboardOpen_ = false;
	std::string keyboardText_;
	bool cantDisplay_ = false;

	int64_t wakeStartedMs_ = 0;
	int64_t lastWakePacketMs_ = 0;
	bool sawStandby_ = false;
	/// For the log of a stop: when Start was called, how many wake-up packets went out.
	int64_t startRequestedMs_ = 0;
	int wakePacketsSent_ = 0;
	/// What the last attempt that could not even start returned (0: none).
	int attemptError_ = 0;
	/// Attempts through PSN whose negotiation failed since the last connection.
	int psnFailures_ = 0;
	int64_t connectStartedMs_ = 0;
	int64_t retryAtMs_ = 0;
	bool reconnecting_ = false;
	int reconnectAttempt_ = 0;
	/// The current attempt reached the stream (cleared when an attempt begins).
	bool attemptConnected_ = false;
	/// The passcode kept from pairing already answered the console in this attempt.
	bool pinAutoSent_ = false;
	/// Between OnConnected and LeaveStreaming: the picture and the controls are live.
	bool streamingLive_ = false;
	/// This start follows a session of ours on the same console by a few seconds:
	/// the console may still hold that one for a moment.
	bool afterOwnSession_ = false;
	std::string lastConsoleId_;
	int64_t lastEndedMs_ = 0;
	int64_t streamingSinceMs_ = 0;
	int64_t startedAtEpochMs_ = 0;
	bool sleepOnStop_ = false;
	int64_t stopAtMs_ = 0;
	bool stopSent_ = false;
	int64_t endingSinceMs_ = 0;
	bool watchdogTripped_ = false;
	int64_t lastIdrRequestMs_ = 0;

	int64_t lastStatsMs_ = 0;
	int32_t lastFramesLost_ = 0;
	VideoStreamInfo pushedVideo_;
	bool pushedHaveVideo_ = false;
	int64_t badSinceMs_ = 0;
	bool unstableReported_ = false;
	// averages for the session summary
	double sumLatencyMs_ = 0;
	double sumLossPct_ = 0;
	double sumBitrateMbps_ = 0;
	int64_t statSamples_ = 0;
	int64_t streamedMs_ = 0;

	// ---- shared with the protocol and input threads
	std::mutex sessionMutex_;
	psr_session *session_ = nullptr;
	Attempt *attempt_ = nullptr;
	std::atomic<uint64_t> liveGeneration_{ 0 };
	std::atomic<int64_t> lastVideoMs_{ 0 };
	std::atomic<int64_t> lastAudioMs_{ 0 };
	std::atomic<double> arrivalJitterMs_{ 0.0 };
	std::atomic<double> arrivalIntervalMs_{ 16.7 };
	std::atomic<uint64_t> unitsReceived_{ 0 };
	// The recording of the stream (see SetRecording); the file is written by the
	// thread that receives the video and closed by the session's own.
	void OpenRecording(bool hevc);
	void CloseRecording();
	std::filesystem::path recordFolder_;
	uint64_t recordMax_ = 0;
	std::mutex recordMutex_;
	FILE *recordFile_ = nullptr;
	std::filesystem::path recordPath_;
	uint64_t recordBytes_ = 0;
	bool recordFull_ = false;
	std::atomic<uint64_t> fecFailures_{ 0 };

	// ---- probe (the handle itself belongs to probeWorker_)
	Probe *probe_ = nullptr;
	std::atomic<uint64_t> probeEpoch_{ 0 };
	/// The last answer, with the epoch of the probe it is for in the bits above the
	/// low 8 (the state). One value: an answer of a probe that was just replaced
	/// cannot pass for one of the new probe (see ProbeState).
	std::atomic<uint64_t> probeAnswer_{ 0 };
	/// When the probe really started asking (0: not yet).
	std::atomic<int64_t> probeStartedMs_{ 0 };
	/// A wake-up packet is queued or being sent: no other is queued meanwhile.
	std::atomic<bool> wakeInFlight_{ false };
};

} // namespace psr
