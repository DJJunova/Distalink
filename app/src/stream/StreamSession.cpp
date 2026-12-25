#include "stream/StreamSession.h"

#include "app/MainThread.h"
#include "audio/AudioOutput.h"
#include "input/InputHub.h"
#include "render/D3DDevice.h"
#include "render/Renderer.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace psr {

namespace {

// A console that has just woken up answers discovery before its Remote Play
// service accepts sessions: keep trying for a while, like the reference client.
constexpr int64_t kConnectRetryWindowAfterWakeMs = 20000;
constexpr int64_t kConnectRetryWindowMs = 8000;
// Without any answer at all the console is off or unplugged: do not make the
// user wait for the whole wake timeout.
constexpr int64_t kNoAnswerTimeoutMs = 12000;
constexpr int64_t kProbeGraceMs = 2500;
// Neither picture nor sound for this long: the connection is dead, even if the
// protocol has not noticed yet.
constexpr int64_t kDeadConnectionMs = 6000;
constexpr int64_t kDeadConnectionSoundOnlyMs = 15000;
constexpr int64_t kVideoStallMs = 2500;
// Keyframes asked for again and again (every 2 s from kVideoStallMs) and still no
// picture: the sound alone would keep a frozen picture on screen for good.
constexpr int64_t kVideoLostMs = 12000;
constexpr int64_t kEndingTimeoutMs = 6000;
constexpr int64_t kStableStreamMs = 15000;
constexpr int64_t kStatsIntervalMs = 250;

int64_t NowUs()
{
	using namespace std::chrono;
	return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

/// The session could not be established, but trying again may work.
bool RetriableWhileConnecting(int reason, bool reconnecting)
{
	switch(reason)
	{
		case -1: // could not even start
		case PSR_QUIT_SESSION_REQUEST_UNKNOWN:
		case PSR_QUIT_SESSION_REQUEST_CONNECTION_REFUSED:
		case PSR_QUIT_CTRL_UNKNOWN:
		case PSR_QUIT_CTRL_CONNECT_FAILED:
		case PSR_QUIT_CTRL_CONNECTION_REFUSED:
		case PSR_QUIT_STREAM_CONNECTION_UNKNOWN:
			return true;
		case PSR_QUIT_SESSION_REQUEST_RP_IN_USE:
		case PSR_QUIT_STREAM_CONNECTION_REMOTE_DISCONNECTED:
			// Right after a drop the console may still hold the old session.
			return reconnecting;
		default:
			return false;
	}
}

/// A running stream ended with this reason: is reconnecting worth it?
bool Reconnectable(int reason)
{
	switch(reason)
	{
		case PSR_QUIT_STREAM_CONNECTION_UNKNOWN:
		case PSR_QUIT_STREAM_CONNECTION_REMOTE_DISCONNECTED:
		case PSR_QUIT_CTRL_UNKNOWN:
		case PSR_QUIT_CTRL_CONNECT_FAILED:
		case PSR_QUIT_SESSION_REQUEST_UNKNOWN:
			return true;
		default:
			return false;
	}
}

int BackoffMs(int attempt)
{
	static const int delays[] = { 300, 1000, 2000, 3000, 5000 };
	const int index = std::clamp(attempt, 0, static_cast<int>(std::size(delays)) - 1);
	return delays[index];
}

struct ReasonText
{
	const char *code;
	std::string message;
	bool canRetry;
};

ReasonText DescribeReason(int reason, const std::string &detail, bool experimental)
{
	ReasonText out{ "connection_failed", "", true };
	switch(reason)
	{
		case PSR_QUIT_SESSION_REQUEST_CONNECTION_REFUSED:
			out.code = "refused";
			out.message = Tr("La console a refusé la connexion. Vérifie que la Lecture à distance est activée sur la console "
							 "(Paramètres > Système > Lecture à distance).",
					"The console refused the connection. Check that Remote Play is enabled on the console "
					"(Settings > System > Remote Play).");
			break;
		case PSR_QUIT_SESSION_REQUEST_RP_IN_USE:
			out.code = "in_use";
			out.message = Tr("La Lecture à distance est déjà utilisée par un autre appareil.",
					"Remote Play is already in use by another device.");
			break;
		case PSR_QUIT_SESSION_REQUEST_RP_CRASH:
			out.code = "rp_crash";
			out.message = Tr("Le service de Lecture à distance de la console ne répond plus. Redémarre la console.",
					"The console's Remote Play service has stopped responding. Restart the console.");
			break;
		case PSR_QUIT_SESSION_REQUEST_RP_VERSION_MISMATCH:
			out.code = "version";
			out.message = Tr("La console refuse cette version du protocole. Distalink doit sans doute être mis à jour.",
					"The console refuses this protocol version. Distalink probably needs an update.");
			out.canRetry = false;
			break;
		case PSR_QUIT_SESSION_REQUEST_UNKNOWN:
			out.code = "request_failed";
			out.message = experimental
					? Tr("La console n'a pas accepté la session. Cette résolution d'essai n'est sans doute pas prise en charge : "
						 "choisis un profil 1080p.",
							"The console did not accept the session. This test resolution is probably not supported: "
							"pick a 1080p profile.")
					: Tr("La console n'a pas répondu à la demande de session, ou l'a refusée. Vérifie que la Lecture à distance est activée "
						 "sur la console et qu'aucun pare-feu ne bloque la connexion.",
							"The console did not answer the session request, or refused it. Check that Remote Play is enabled on the "
							"console and that no firewall is blocking the connection.");
			break;
		case PSR_QUIT_CTRL_UNKNOWN:
		case PSR_QUIT_CTRL_CONNECT_FAILED:
		case PSR_QUIT_CTRL_CONNECTION_REFUSED:
			out.code = "ctrl_failed";
			out.message = Tr("La connexion de contrôle avec la console a échoué.", "The control connection to the console failed.");
			break;
		case PSR_QUIT_STREAM_CONNECTION_UNKNOWN:
			out.code = "connection_lost";
			out.message = Tr("La connexion au flux a été perdue.", "The stream connection was lost.");
			break;
		case PSR_QUIT_STREAM_CONNECTION_REMOTE_DISCONNECTED:
			out.code = "remote_disconnected";
			out.message = Tr("La console a mis fin à la session.", "The console ended the session.");
			break;
		case PSR_QUIT_STREAM_CONNECTION_REMOTE_SHUTDOWN:
			// (the console going to rest mode or turning off while a session was set up)
			out.code = "remote_shutdown";
			out.message = Tr("La console s'est éteinte ou mise en mode repos.", "The console turned off or entered rest mode.");
			break;
		case PSR_QUIT_PSN_REGIST_FAILED:
			out.code = "psn_failed";
			out.message = Tr("L'enregistrement de la console via PSN a échoué.", "Registering the console through PSN failed.");
			break;
		case -1:
			out.code = "start_failed";
			out.message = Tr("Impossible de démarrer la session.", "The session could not be started.");
			break;
		default:
			out.message = Tr("La session s'est terminée de façon inattendue.", "The session ended unexpectedly.");
			break;
	}
	if(!detail.empty())
		out.message += std::string(" (") + detail + ")";
	return out;
}

/// An attempt through PlayStation Network that could not even start, in the
/// user's words: what failed (error: see PSR_ERR_PSN_*), and what to do about it.
std::string PsnFailureMessage(int error, const std::string &detail)
{
	std::string reason;
	switch(error)
	{
		case PSR_ERR_PSN_SESSION:
			reason = Tr("le PlayStation Network a refusé la session ou ne répond pas", "PlayStation Network refused the session or does not answer");
			break;
		case PSR_ERR_PSN_CONSOLE:
			reason = Tr("la console n'a pas répondu par le PlayStation Network", "the console did not answer through PlayStation Network");
			break;
		case PSR_ERR_PSN_UPNP:
			reason = Tr("le routeur n'a pas pu être interrogé (UPnP)", "the router could not be asked for a port (UPnP)");
			break;
		case PSR_ERR_PSN_LOCAL:
			reason = Tr("ce PC n'a pas pu préparer sa part de la connexion", "this PC could not prepare its side of the connection");
			break;
		default:
			reason = Tr("la négociation a échoué", "the negotiation failed");
			if(!detail.empty())
				reason += " (" + detail + ")";
			break;
	}
	return std::string(Tr("La connexion par Internet (PlayStation Network) n'a pas pu s'ouvrir : ",
				   "The connection over the Internet (PlayStation Network) could not be opened: "))
			+ reason
			+ Tr(". Chez toi, joue par le réseau local ; sinon réessaie plus tard ou reconnecte ton compte PSN dans Réglages > Connexion.",
					". At home, play over the local network; otherwise try again later or sign in to PSN again in Settings > Connection.");
}

} // namespace

const char *StreamPhaseName(StreamPhase phase)
{
	switch(phase)
	{
		case StreamPhase::Waking:
			return "waking";
		case StreamPhase::Connecting:
			return "connecting";
		case StreamPhase::Pin:
			return "pin";
		case StreamPhase::Streaming:
			return "streaming";
		case StreamPhase::Reconnecting:
			return "reconnecting";
		case StreamPhase::Ending:
			return "ending";
		case StreamPhase::Error:
			return "error";
		default:
			return "idle";
	}
}

struct StreamSession::Attempt
{
	StreamSession *owner;
	uint64_t generation;
};

struct StreamSession::Probe
{
	StreamSession *owner;
	uint64_t epoch;
	psr_discovery *handle = nullptr;
};

struct StreamSession::CoreEvent
{
	int type = 0;
	int i0 = 0;
	int i1 = 0;
	std::string text;
};

StreamSession::StreamSession(D3DDevice *device, Renderer *renderer, AudioOutput *audio, InputHub *input)
	: device_(device), renderer_(renderer), audio_(audio), input_(input)
{
}

StreamSession::~StreamSession()
{
	Shutdown();
}

template <typename Function>
bool StreamSession::WithSession(Function &&function)
{
	std::lock_guard lock(sessionMutex_);
	if(!session_)
		return false;
	return function(session_) == 0;
}

void StreamSession::Changed()
{
	if(callbacks_.changed)
		callbacks_.changed();
}

void StreamSession::SetPhase(StreamPhase phase)
{
	if(phase_ == phase)
		return;
	phase_ = phase;
	Changed();
}

StreamSnapshot StreamSession::Snapshot() const
{
	StreamSnapshot snapshot;
	snapshot.phase = phase_;
	if(phase_ == StreamPhase::Idle)
		return snapshot;
	snapshot.consoleId = request_.console.id;
	snapshot.profileId = request_.profileId;
	snapshot.startedAtMs = startedAtEpochMs_;
	snapshot.errorCode = errorCode_;
	snapshot.errorMessage = errorMessage_;
	snapshot.errorCanRetry = errorCanRetry_;
	snapshot.pinIncorrect = pinIncorrect_;
	snapshot.haveVideo = pushedHaveVideo_;
	snapshot.video = pushedVideo_;
	snapshot.fps = request_.fps;
	snapshot.keyboardOpen = keyboardOpen_;
	snapshot.keyboardText = keyboardText_;
	snapshot.internet = request_.internet;
	snapshot.reconnectAttempt = reconnectAttempt_;
	snapshot.reconnectAttempts = request_.reconnectAttempts;
	snapshot.carriesAudio = !request_.disableAudio;
	snapshot.carriesVideo = !request_.disableVideo;
	snapshot.requestedBitrateKbps = request_.bitrateKbps;
	return snapshot;
}

// ------------------------------------------------------------------ lifecycle

void StreamSession::Start(StreamRequest request)
{
	if(phase_ != StreamPhase::Idle)
	{
		// Replace whatever is running. (Destroying the session stops it: no stop is
		// sent from here, where it could hold the window up.)
		++generation_;
		liveGeneration_ = 0;
		CancelPsnNegotiation();
		ReleaseSessionAsync();
		if(phase_ == StreamPhase::Streaming)
			LeaveStreaming();
		Finish();
	}

	// The console may keep the session it just had for a moment: "in use" is then
	// worth another try rather than an error.
	afterOwnSession_ = !lastConsoleId_.empty() && lastConsoleId_ == request.console.id && SteadyMs() - lastEndedMs_ < 10000;
	request_ = std::move(request);
	errorCode_.clear();
	errorMessage_.clear();
	errorCanRetry_ = false;
	startedAtEpochMs_ = 0;
	streamedMs_ = 0;
	sumLatencyMs_ = sumLossPct_ = sumBitrateMbps_ = 0;
	statSamples_ = 0;
	unstableReported_ = false;
	badSinceMs_ = 0;
	sawStandby_ = false;
	lastWakePacketMs_ = 0;
	reconnecting_ = false;
	reconnectAttempt_ = 0;
	startRequestedMs_ = SteadyMs();
	wakePacketsSent_ = 0;
	psnFailures_ = 0;
	// (cleared by the packet's own task; a packet of the session before that is still
	// on its way does no harm)
	wakeInFlight_ = false;

	LogInfo("session", "Starting a stream to '{}' ({}): {}x{} at {} fps, {} kb/s, codec {}{}{}{}{}{}{}", request_.console.name, request_.console.host,
			request_.width, request_.height, request_.fps, request_.bitrateKbps, request_.codec,
			request_.tenBitSdr ? " (for its 10 bits, shown as SDR)" : "",
			request_.dynamicRange == PSR_RANGE_SDR ? ", range asked: SDR" : request_.dynamicRange == PSR_RANGE_HDR ? ", range asked: HDR" : "",
			request_.streamingType != 0 ? ", streaming type " + std::to_string(request_.streamingType) : std::string(),
			request_.internet ? ", through PSN" : "", request_.disableVideo ? ", without picture" : "",
			request_.disableAudio ? ", without sound" : "");

	if(request_.internet || request_.knownReady)
	{
		phase_ = StreamPhase::Connecting;
		BeginConnect();
	}
	else
	{
		phase_ = StreamPhase::Waking;
		wakeStartedMs_ = SteadyMs();
		BeginProbe();
	}
	Changed();
}

void StreamSession::Stop(bool sleepConsole)
{
	switch(phase_)
	{
		case StreamPhase::Idle:
		case StreamPhase::Ending:
			return;
		case StreamPhase::Error:
			ClearError();
			return;
		default:
			break;
	}

	// (while the console is woken up, or between two attempts, this line is the only
	// trace a stop leaves: without it a cancel reads like a stall in the log)
	LogInfo("session", "Stop asked while {}, {} ms after the start, {} wake-up packet(s) sent{}", StreamPhaseName(phase_),
			SteadyMs() - startRequestedMs_, wakePacketsSent_, sleepConsole ? ", rest mode asked" : "");

	const bool attemptInFlight = phase_ != StreamPhase::Waking && retryAtMs_ == 0;
	if(!attemptInFlight)
	{
		++generation_;
		liveGeneration_ = 0;
		ReleaseSessionAsync();
		Finish();
		return;
	}

	const bool wasStreaming = phase_ == StreamPhase::Streaming;
	if(wasStreaming)
		LeaveStreaming();
	const int64_t now = SteadyMs();
	sleepOnStop_ = sleepConsole && wasStreaming;
	endingSinceMs_ = now;
	stopSent_ = false;
	stopAtMs_ = now;
	if(sleepOnStop_)
	{
		if(WithSession([](psr_session *session) { return psr_session_goto_bed(session); }))
		{
			LogInfo("session", "Asked the console to enter rest mode");
			// Leave the order time to go out before the connection closes.
			stopAtMs_ = now + 700;
		}
	}
	phase_ = StreamPhase::Ending;
	Changed();
	Tick();
}

void StreamSession::Abort()
{
	if(phase_ == StreamPhase::Idle)
		return;
	LogInfo("session", "Session dropped while {}, {} ms after the start, {} wake-up packet(s) sent", StreamPhaseName(phase_),
			SteadyMs() - startRequestedMs_, wakePacketsSent_);
	++generation_;
	liveGeneration_ = 0;
	CancelPsnNegotiation();
	ReleaseSessionAsync();
	if(phase_ == StreamPhase::Streaming)
		LeaveStreaming();
	Finish();
}

void StreamSession::RequestStop()
{
	{
		std::lock_guard lock(sessionMutex_);
		if(!session_)
			return; // still being created: asked again on the next tick
	}
	CancelPsnNegotiation();
	StopSessionAsync();
	stopSent_ = true;
}

/// Asks the session to end, from the worker thread. The library's stop waits for a
/// lock that its own thread keeps while it measures the link, a second or two with
/// a console that answers and up to thirty without: the window must not wait too.
void StreamSession::StopSessionAsync()
{
	worker_.Post([this] {
		psr_session *session;
		{
			std::lock_guard lock(sessionMutex_);
			session = session_;
		}
		// Sessions are only destroyed on this thread: the pointer is good here.
		if(session)
			psr_session_stop(session);
	});
}

/// An attempt through PSN that has not reached the stream yet is negotiating on the
/// worker thread, where nothing else can run until it returns: only this call, made
/// from here, interrupts it. It does not wait.
void StreamSession::CancelPsnNegotiation()
{
	if(!request_.internet || attemptConnected_)
		return;
	std::lock_guard lock(sessionMutex_);
	if(session_)
		psr_session_psn_cancel(session_, 1);
}

void StreamSession::ClearError()
{
	if(phase_ != StreamPhase::Error)
		return;
	errorCode_.clear();
	errorMessage_.clear();
	phase_ = StreamPhase::Idle;
	Changed();
}

void StreamSession::Shutdown()
{
	callbacks_ = {};
	++generation_;
	liveGeneration_ = 0;
	{
		std::lock_guard lock(sessionMutex_);
		if(session_ && request_.internet)
			psr_session_psn_cancel(session_, 1);
	}
	ReleaseSessionAsync(); // stops the session, then waits for its threads
	StopProbe();
	worker_.Stop();
	probeWorker_.Stop();
	if(phase_ == StreamPhase::Streaming)
		LeaveStreaming();
	Cleanup();
	phase_ = StreamPhase::Idle;
}

void StreamSession::Cleanup()
{
	retryAtMs_ = 0;
	StopProbe();
	renderer_->SetStreaming(false);
	decoder_.Close();
	CloseRecording();
	audio_->Close();
	input_->SetStateSink(nullptr);
	input_->StopFeedback();
	keyboardOpen_ = false;
	keyboardText_.clear();
	cantDisplay_ = false;
	pinIncorrect_ = false;
	reconnecting_ = false;
	reconnectAttempt_ = 0;
	stopSent_ = false;
	stopAtMs_ = 0;
	sleepOnStop_ = false;
	watchdogTripped_ = false;
	pushedHaveVideo_ = false;
	pushedVideo_ = {};
}

void StreamSession::Finish(bool notify)
{
	Cleanup();
	if(startedAtEpochMs_ != 0 && callbacks_.summary)
	{
		SessionSummary summary;
		summary.valid = true;
		summary.startedAtMs = startedAtEpochMs_;
		summary.durationSec = static_cast<int>(streamedMs_ / 1000);
		summary.profileName = request_.profileName;
		if(statSamples_ > 0)
		{
			summary.avgLatencyMs = sumLatencyMs_ / static_cast<double>(statSamples_);
			summary.lossPct = sumLossPct_ / static_cast<double>(statSamples_);
			summary.avgBitrateMbps = sumBitrateMbps_ / static_cast<double>(statSamples_);
		}
		callbacks_.summary(request_.console.id, summary);
	}
	startedAtEpochMs_ = 0;
	lastConsoleId_ = request_.console.id;
	lastEndedMs_ = SteadyMs();
	phase_ = StreamPhase::Idle;
	if(notify)
		Changed();
}

void StreamSession::Fail(const std::string &code, const std::string &message, bool canRetry)
{
	LogError("session", "Stream failed ({}): {}", code, message);
	++generation_;
	liveGeneration_ = 0;
	ReleaseSessionAsync();
	if(phase_ == StreamPhase::Streaming)
		LeaveStreaming();
	// (announced once, as a failure: an "ended" in between would show the main
	// window for an instant before the error)
	Finish(false);
	errorCode_ = code;
	errorMessage_ = message;
	errorCanRetry_ = canRetry;
	phase_ = StreamPhase::Error;
	Changed();
}

void StreamSession::LeaveStreaming()
{
	// Once per connection: an end that turns into a failure passes here twice, and
	// the time spent streaming must not be counted twice.
	if(!streamingLive_)
		return;
	streamingLive_ = false;
	streamedMs_ += SteadyMs() - streamingSinceMs_;
	input_->SetStateSink(nullptr);
	input_->StopFeedback();
	if(callbacks_.streaming)
		callbacks_.streaming(false);
}

// ------------------------------------------------------- probing and waking up

void PSR_CALL StreamSession::ProbeCallback(const psr_host_info *hosts, size_t count, void *user)
{
	auto *probe = static_cast<Probe *>(user);
	StreamSession *self = probe->owner;
	if(self->probeEpoch_.load() != probe->epoch)
		return;
	// Stored with its epoch in one go: should the probe be replaced between the
	// check above and this, its answer still cannot pass for one of the new probe.
	const int state = count > 0 ? hosts[0].state : PSR_HOST_STATE_UNKNOWN;
	self->probeAnswer_ = (probe->epoch << 8) | static_cast<uint64_t>(state & 0xff);
	MainThread::Post([self] { self->Tick(); });
}

int StreamSession::ProbeState() const
{
	const uint64_t answer = probeAnswer_.load();
	if((answer >> 8) != probeEpoch_.load())
		return PSR_HOST_STATE_UNKNOWN;
	return static_cast<int>(answer & 0xff);
}

void StreamSession::BeginProbe()
{
	StopProbe();
	const uint64_t epoch = ++probeEpoch_;
	auto *probe = new Probe{ this, epoch };
	probe_ = probe;
	probeStartedMs_ = 0;
	const std::string host = request_.console.host;
	probeWorker_.Post([this, probe, host] {
		probe->handle = psr_discovery_start_host(host.c_str(), 400, ProbeCallback, probe);
		if(!probe->handle)
			LogWarn("session", "Cannot probe {}", host);
		// From here the console has been asked (or could not be): what TickWaking
		// waits for an answer is counted from now.
		if(probeEpoch_.load() == probe->epoch)
			probeStartedMs_ = SteadyMs();
	});
}

void StreamSession::StopProbe()
{
	if(!probe_)
		return;
	Probe *probe = probe_;
	probe_ = nullptr;
	++probeEpoch_;
	probeWorker_.Post([probe] {
		if(probe->handle)
			psr_discovery_stop(probe->handle);
		delete probe;
	});
}

void StreamSession::OnConsoleStatus(const std::string &consoleId, ConsoleStatus status)
{
	if(consoleId != request_.console.id)
		return;
	if(phase_ == StreamPhase::Waking && status == ConsoleStatus::Ready)
	{
		probeAnswer_ = (probeEpoch_.load() << 8) | static_cast<uint64_t>(PSR_HOST_STATE_READY);
		Tick();
	}
	else if(phase_ == StreamPhase::Reconnecting && status == ConsoleStatus::Standby && retryAtMs_ != 0)
	{
		Fail("standby", Tr("La console est passée en mode repos.", "The console went into rest mode."), true);
	}
}

void StreamSession::TickWaking(int64_t now)
{
	const int state = ProbeState();
	const int64_t elapsed = now - wakeStartedMs_;

	if(state == PSR_HOST_STATE_READY)
	{
		StopProbe();
		phase_ = StreamPhase::Connecting;
		BeginConnect();
		Changed();
		return;
	}

	const bool canWake = request_.wakeOnConnect && request_.console.registered;
	if(state == PSR_HOST_STATE_STANDBY)
	{
		if(!sawStandby_)
		{
			sawStandby_ = true;
			LogInfo("session", "The console is in rest mode{}", canWake ? "; waking it up" : "");
		}
		if(!canWake)
		{
			Fail("standby", Tr("La console est en mode repos. Active « Réveiller la console » dans les réglages ou allume-la.",
								   "The console is in rest mode. Enable \"Wake the console\" in the settings or turn it on."),
					true);
			return;
		}
	}

	// Without an answer the last known state may simply be out of date: a wake-up
	// packet costs nothing and is ignored by a console that is already on.
	// (one at a time: with a host name to resolve, sending one can take longer than
	// the second between two, and they would pile up)
	const bool sendWake = canWake && (state == PSR_HOST_STATE_STANDBY || sawStandby_ || elapsed > 1500);
	if(sendWake && now - lastWakePacketMs_ >= 1000 && !wakeInFlight_.load())
	{
		lastWakePacketMs_ = now;
		wakePacketsSent_++;
		wakeInFlight_ = true;
		const std::string host = request_.console.host;
		const std::string key = request_.console.RegistKeyText();
		const bool ps5 = request_.console.ps5;
		Probe *probe = probe_;
		probeWorker_.Post([this, probe, host, key, ps5] {
			// From the probe's own socket (this worker started the probe, and stops and
			// frees it only after this task): a throwaway socket would first look for
			// a free port past the discovery sockets already open, logging each one
			// it skips (three lines per packet).
			const int result = probe && probe->handle ? psr_discovery_wakeup(probe->handle, host.c_str(), key.c_str(), ps5 ? 1 : 0)
													  : psr_wakeup(host.c_str(), key.c_str(), ps5 ? 1 : 0);
			wakeInFlight_ = false;
			if(result != 0)
				LogWarn("session", "Wake-up packet not sent: {}", psr_error_string(result));
		});
	}

	if(!sawStandby_ && state == PSR_HOST_STATE_UNKNOWN)
	{
		// A console reached through a typed address may be behind a router that
		// does not forward discovery: try to connect anyway.
		if(request_.console.manual && elapsed > kProbeGraceMs)
		{
			LogInfo("session", "No answer to discovery from {}; trying a direct connection", request_.console.host);
			StopProbe();
			phase_ = StreamPhase::Connecting;
			BeginConnect();
			Changed();
			return;
		}
		// Counted from the moment the probe really asked (it may have been held up,
		// by a host name to resolve for instance), within the wake-up timeout in all.
		const int64_t probeStarted = probeStartedMs_.load();
		const int64_t asked = probeStarted != 0 ? now - probeStarted : 0;
		if(asked > kNoAnswerTimeoutMs || elapsed > std::max(kNoAnswerTimeoutMs, static_cast<int64_t>(request_.wakeTimeoutSec) * 1000))
		{
			Fail("unreachable",
					Tr("La console ne répond pas. Vérifie qu'elle est allumée ou en mode repos, et connectée au même réseau que ce PC.",
							"The console does not answer. Check that it is on or in rest mode, and on the same network as this PC."),
					true);
			return;
		}
	}
	else if(elapsed > static_cast<int64_t>(request_.wakeTimeoutSec) * 1000)
	{
		Fail("wake_timeout",
				Tr("La console ne s'est pas réveillée à temps. Vérifie que « Activer la mise en marche de la PS5 depuis le réseau » "
				   "est coché dans ses réglages d'économie d'énergie.",
						"The console did not wake up in time. Check that \"Enable Turning On PS5 from Network\" is ticked in its "
						"power saving settings."),
				true);
	}
}

// ------------------------------------------------------------------ connecting

void StreamSession::BeginConnect()
{
	connectStartedMs_ = SteadyMs();
	BeginAttempt();
}

void StreamSession::BeginAttempt()
{
	const uint64_t generation = ++generation_;
	retryAtMs_ = 0;
	pinIncorrect_ = false;
	watchdogTripped_ = false;
	attemptConnected_ = false;
	pinAutoSent_ = false;
	attemptError_ = 0;
	cantDisplay_ = false;
	if(request_.internet && callbacks_.psnToken)
	{
		// A session can outlive the token it started with: reconnecting with the
		// old one would be refused every time.
		const std::string token = callbacks_.psnToken();
		if(!token.empty())
			request_.psnToken = token;
	}
	const int64_t now = SteadyMs();
	lastVideoMs_ = now;
	lastAudioMs_ = now;
	arrivalJitterMs_ = 0.0;
	arrivalIntervalMs_ = 1000.0 / std::max(1, request_.fps);

	if(!request_.disableVideo)
	{
		const bool hevc = request_.console.ps5 && request_.codec != PSR_CODEC_H264;
		decoder_.SetHdrExpected(hevc && request_.codec == PSR_CODEC_H265_HDR);
		if(!decoder_.Open(hevc, request_.hardwareDecode, device_, [this](AVFrame *frame) { renderer_->SubmitFrame(frame); }))
		{
			Fail("decoder", Tr("Impossible d'ouvrir le décodeur vidéo.", "The video decoder could not be opened."), false);
			return;
		}
		OpenRecording(hevc);
		renderer_->SetStreaming(true);
	}
	liveGeneration_ = generation;

	StreamRequest request = request_;
	worker_.Post([this, generation, request = std::move(request)] {
		psr_session_config config{};
		config.target = request.console.target;
		config.host = request.console.host.c_str();
		std::memcpy(config.regist_key, request.console.registKey.data(), sizeof(config.regist_key));
		std::memcpy(config.morning, request.console.morning.data(), sizeof(config.morning));
		config.width = static_cast<uint32_t>(request.width);
		config.height = static_cast<uint32_t>(request.height);
		config.max_fps = static_cast<uint32_t>(request.fps);
		config.bitrate_kbps = static_cast<uint32_t>(request.bitrateKbps);
		config.codec = request.codec;
		config.dynamic_range = request.dynamicRange;
		config.streaming_type = request.streamingType;
		config.enable_dualsense = request.dualsense ? 1 : 0;
		config.enable_idr_on_fec_failure = request.idrOnFecFailure ? 1 : 0;
		config.packet_loss_max = request.packetLossMax;
		config.disable_audio = request.disableAudio ? 1 : 0;
		config.disable_video = request.disableVideo ? 1 : 0;
		config.enable_keyboard = request.consoleKeyboard ? 1 : 0;
		if(request.internet)
		{
			config.psn_token = request.psnToken.c_str();
			std::memcpy(config.psn_account_id, request.accountId.data(), sizeof(config.psn_account_id));
			config.port_guessing = request.portGuessing ? 1 : 0;
			config.port_guess_count = std::clamp(request.portGuessCount, 1, 500);
			config.port_guess_sockets = std::clamp(request.portGuessSockets, 1, 1000);
		}

		psr_session_callbacks callbacks{};
		callbacks.video = request.disableVideo ? nullptr : VideoCallback;
		callbacks.audio_format = AudioFormatCallback;
		callbacks.audio = AudioCallback;
		callbacks.haptics = HapticsCallback;
		callbacks.event = EventCallback;

		auto *attempt = new Attempt{ this, generation };
		int error = 0;
		psr_session *session = psr_session_create(&config, &callbacks, attempt, &error);
		if(!session)
		{
			delete attempt;
			MainThread::Post([this, generation, error] { OnAttemptFailed(generation, error); });
			return;
		}

		bool keep;
		{
			std::lock_guard lock(sessionMutex_);
			keep = liveGeneration_.load() == generation;
			if(keep)
			{
				session_ = session;
				attempt_ = attempt;
			}
		}
		if(!keep)
		{
			// Cancelled while the session was being prepared.
			psr_session_destroy(session);
			delete attempt;
			return;
		}

		int result = 0;
		if(request.internet)
			result = psr_session_psn_connect(session, request.deviceUid.data(), request.deviceUid.size());
		if(result == 0)
			result = psr_session_start(session);
		if(result != 0)
		{
			{
				std::lock_guard lock(sessionMutex_);
				if(session_ == session)
				{
					session_ = nullptr;
					attempt_ = nullptr;
				}
			}
			psr_session_destroy(session);
			delete attempt;
			MainThread::Post([this, generation, result] { OnAttemptFailed(generation, result); });
		}
	});
}

void StreamSession::ReleaseSessionAsync()
{
	worker_.Post([this] {
		psr_session *session;
		Attempt *attempt;
		{
			std::lock_guard lock(sessionMutex_);
			session = session_;
			attempt = attempt_;
			session_ = nullptr;
			attempt_ = nullptr;
		}
		if(session)
			psr_session_destroy(session); // waits for the protocol threads
		delete attempt;
	});
}

void StreamSession::OnAttemptFailed(uint64_t generation, int error)
{
	if(generation != generation_)
		return;
	// (kept for HandleEnd: through PSN, which step failed decides what the user is told)
	attemptError_ = error;
	HandleEnd(-1, true, psr_error_string(error));
}

void StreamSession::ScheduleRetry(int delayMs)
{
	// The next attempt opens its own decoder. Drop the old surfaces and
	// frame-pacing timer while waiting for the console to answer again.
	renderer_->SetStreaming(false);
	decoder_.Close();
	CloseRecording();
	retryAtMs_ = SteadyMs() + delayMs;
}

void StreamSession::OnConnected()
{
	const int64_t now = SteadyMs();
	LogInfo("session", "Connected{}", reconnecting_ ? " again" : "");
	attemptConnected_ = true;
	streamingLive_ = true;
	afterOwnSession_ = false;
	psnFailures_ = 0;
	streamingSinceMs_ = now;
	if(startedAtEpochMs_ == 0)
		startedAtEpochMs_ = EpochMs();
	pinIncorrect_ = false;
	watchdogTripped_ = false;
	lastVideoMs_ = now;
	lastAudioMs_ = now;
	badSinceMs_ = 0;
	lastStatsMs_ = now;
	lastFramesLost_ = 0;

	input_->SetPs5(request_.console.ps5);
	input_->SetStateSink([this](const psr_controller_state &state) {
		std::lock_guard lock(sessionMutex_);
		if(session_)
			psr_session_set_controller(session_, &state);
	});

	const bool restored = reconnecting_;
	phase_ = StreamPhase::Streaming;
	if(callbacks_.streaming)
		callbacks_.streaming(true);
	if(restored && callbacks_.toast)
		callbacks_.toast("success", Tr("Connexion rétablie.", "Connection restored."));
	Changed();
}

void StreamSession::HandleEnd(int reason, bool isError, const std::string &detail)
{
	const StreamPhase phase = phase_;
	if(phase == StreamPhase::Idle || phase == StreamPhase::Error || phase == StreamPhase::Waking)
		return;

	LogInfo("session", "Session ended: reason {} ({}){}{}", reason, isError ? "error" : "normal", detail.empty() ? "" : ", ", detail);

	// This attempt is over: ignore anything else it may still report.
	++generation_;
	liveGeneration_ = 0;
	ReleaseSessionAsync();
	const bool watchdog = watchdogTripped_;
	watchdogTripped_ = false;
	if(phase == StreamPhase::Streaming)
		LeaveStreaming();

	if(phase == StreamPhase::Ending)
	{
		Finish();
		return;
	}

	if(phase == StreamPhase::Streaming)
	{
		if(!isError && !watchdog)
		{
			if(reason == PSR_QUIT_STREAM_CONNECTION_REMOTE_SHUTDOWN && callbacks_.toast)
				callbacks_.toast("info", Tr("La console s'est éteinte ou mise en mode repos.", "The console turned off or entered rest mode."));
			Finish();
			return;
		}
		if(request_.autoReconnect && (watchdog || Reconnectable(reason)) && reconnectAttempt_ < request_.reconnectAttempts)
		{
			LogWarn("session", "Connection lost; reconnecting");
			reconnecting_ = true;
			phase_ = StreamPhase::Reconnecting;
			ScheduleRetry(BackoffMs(reconnectAttempt_));
			Changed();
			return;
		}
		const ReasonText text = DescribeReason(watchdog ? PSR_QUIT_STREAM_CONNECTION_UNKNOWN : reason, detail, false);
		Fail(text.code, text.message, text.canRetry);
		return;
	}

	// Connecting, Pin or Reconnecting: the attempt never reached the stream.
	bool retriable = RetriableWhileConnecting(reason, reconnecting_ || afterOwnSession_);
	// Through PSN, an attempt that could not even start has cost seconds of
	// negotiation, and what refused it (PSN itself, or the console's side of it)
	// does not change from one second to the next: one more try at most.
	const bool psnNegotiation = request_.internet && reason == -1;
	// (not while reconnecting a stream that was up: that one keeps its own count of
	// attempts, net.reconnectAttempts, to ride out a network that dropped for a moment)
	if(psnNegotiation && !reconnecting_)
	{
		retriable = retriable && psnFailures_ == 0;
		psnFailures_++;
	}
	// (through PSN it is not the console that is "not ready yet")
	const auto logRetry = [&] {
		if(request_.internet)
		{
			LogInfo("session", "The connection through PlayStation Network failed ({}); trying again",
					detail.empty() ? std::string(DescribeReason(reason, "", false).code) : detail);
		}
		else
			LogInfo("session", "The console is not ready yet; trying again");
	};
	if(reconnecting_)
	{
		if(retriable && reconnectAttempt_ < request_.reconnectAttempts)
		{
			if(request_.internet)
				logRetry();
			phase_ = StreamPhase::Reconnecting;
			ScheduleRetry(BackoffMs(reconnectAttempt_));
			Changed();
			return;
		}
		const std::string why = psnNegotiation ? PsnFailureMessage(attemptError_, detail) : DescribeReason(reason, detail, false).message;
		Fail("reconnect_failed",
				std::string(Tr("La connexion a été perdue et n'a pas pu être rétablie. ", "The connection was lost and could not be restored. ")) + why,
				true);
		return;
	}

	const int64_t window = lastWakePacketMs_ != 0 ? kConnectRetryWindowAfterWakeMs : kConnectRetryWindowMs;
	if(retriable && SteadyMs() - connectStartedMs_ < window)
	{
		logRetry();
		phase_ = StreamPhase::Connecting;
		ScheduleRetry(1000);
		Changed();
		return;
	}
	if(psnNegotiation)
	{
		Fail("psn_failed", PsnFailureMessage(attemptError_, detail), true);
		return;
	}
	const ReasonText text = DescribeReason(reason, detail, request_.experimental);
	Fail(text.code, text.message, text.canRetry);
}

// ------------------------------------------------------------------ recording

void StreamSession::SetRecording(std::filesystem::path folder, uint64_t maxBytes)
{
	recordFolder_ = std::move(folder);
	recordMax_ = recordFolder_.empty() ? 0 : maxBytes;
}

void StreamSession::OpenRecording(bool hevc)
{
	if(recordMax_ == 0)
		return;
	CloseRecording();
	SYSTEMTIME now{};
	GetLocalTime(&now);
	wchar_t name[64];
	swprintf_s(name, L"flux-%04u%02u%02u-%02u%02u%02u.%ls", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
			hevc ? L"h265" : L"h264");
	std::error_code ec;
	std::filesystem::create_directories(recordFolder_, ec);
	const std::filesystem::path file = recordFolder_ / name;
	std::lock_guard lock(recordMutex_);
	recordBytes_ = 0;
	recordFull_ = false;
	recordPath_ = file;
	if(_wfopen_s(&recordFile_, file.c_str(), L"wb") != 0)
		recordFile_ = nullptr;
	if(recordFile_)
		LogInfo("session", "Recording the stream as received to {} ({} MB at most)", Narrow(file.wstring()), recordMax_ >> 20);
	else
		LogWarn("session", "Cannot record the stream to {}", Narrow(file.wstring()));
}

void StreamSession::CloseRecording()
{
	std::lock_guard lock(recordMutex_);
	if(!recordFile_)
		return;
	std::fclose(recordFile_);
	recordFile_ = nullptr;
	if(recordBytes_ == 0)
	{
		// (a connection that brought no picture leaves no file)
		std::error_code ec;
		std::filesystem::remove(recordPath_, ec);
		return;
	}
	LogInfo("session", "Recording of the stream closed: {} MB", recordBytes_ >> 20);
}

// ------------------------------------------------------------------ callbacks

int32_t PSR_CALL StreamSession::VideoCallback(const uint8_t *buffer, size_t size, int32_t framesLost, int32_t frameRecovered, void *user)
{
	auto *attempt = static_cast<Attempt *>(user);
	StreamSession *self = attempt->owner;
	if(self->liveGeneration_.load(std::memory_order_relaxed) != attempt->generation)
		return 1;

	// How regularly pictures arrive: the best single indicator of network quality.
	static thread_local int64_t previousUs = 0;
	const int64_t nowUs = NowUs();
	if(previousUs != 0)
	{
		const double delta = static_cast<double>(nowUs - previousUs) / 1000.0;
		if(delta > 1.0 && delta < 250.0)
		{
			const double interval = self->arrivalIntervalMs_.load() * 0.97 + delta * 0.03;
			self->arrivalIntervalMs_ = interval;
			self->arrivalJitterMs_ = self->arrivalJitterMs_.load() * 0.95 + std::fabs(delta - interval) * 0.05;
		}
	}
	previousUs = nowUs;
	self->lastVideoMs_ = nowUs / 1000;
	self->unitsReceived_++;

	if(self->recordMax_ != 0)
	{
		std::lock_guard lock(self->recordMutex_);
		if(self->recordFile_ && !self->recordFull_)
		{
			// (a stream is only readable whole: once the limit is reached, nothing more)
			if(self->recordBytes_ + size > self->recordMax_)
				self->recordFull_ = true;
			else
			{
				std::fwrite(buffer, 1, size, self->recordFile_);
				self->recordBytes_ += size;
			}
		}
	}
	const bool decoded = self->decoder_.Submit(buffer, size, framesLost);
	// After a decoder restart only a keyframe can resume the picture: reporting
	// a failure makes the console send one.
	if(self->decoder_.TakeKeyframeRequest())
		return 0;
	return decoded ? 1 : 0;
}

void PSR_CALL StreamSession::AudioFormatCallback(uint32_t channels, uint32_t rate, void *user)
{
	auto *attempt = static_cast<Attempt *>(user);
	StreamSession *self = attempt->owner;
	if(self->liveGeneration_.load() != attempt->generation)
		return;
	self->audio_->Open(channels, rate);
}

void PSR_CALL StreamSession::AudioCallback(const int16_t *pcm, size_t frames, void *user)
{
	auto *attempt = static_cast<Attempt *>(user);
	StreamSession *self = attempt->owner;
	if(self->liveGeneration_.load(std::memory_order_relaxed) != attempt->generation)
		return;
	self->lastAudioMs_ = SteadyMs();
	self->audio_->Push(pcm, frames);
}

void PSR_CALL StreamSession::HapticsCallback(const uint8_t *buffer, size_t size, void *user)
{
	auto *attempt = static_cast<Attempt *>(user);
	StreamSession *self = attempt->owner;
	if(self->liveGeneration_.load(std::memory_order_relaxed) != attempt->generation)
		return;
	self->input_->PushHaptics(buffer, size);
}

void PSR_CALL StreamSession::EventCallback(const psr_event *event, void *user)
{
	auto *attempt = static_cast<Attempt *>(user);
	StreamSession *self = attempt->owner;
	const uint64_t generation = attempt->generation;
	const bool live = self->liveGeneration_.load() == generation;

	// Controller feedback goes straight to the controller: no detour, no delay.
	switch(event->type)
	{
		case PSR_EVENT_RUMBLE:
			if(live)
				self->input_->Rumble(event->rumble_left, event->rumble_right);
			return;
		case PSR_EVENT_TRIGGER_EFFECTS:
			if(live)
				self->input_->TriggerEffects(event->trigger_type_left, event->trigger_left, event->trigger_type_right, event->trigger_right);
			return;
		case PSR_EVENT_MOTION_RESET:
			if(live)
				self->input_->ResetMotion();
			return;
		case PSR_EVENT_LED_COLOR:
			if(live)
				self->input_->SetLed(event->led[0], event->led[1], event->led[2]);
			return;
		case PSR_EVENT_PLAYER_INDEX:
			if(live)
				self->input_->SetPlayerIndex(event->i0);
			return;
		case PSR_EVENT_HAPTIC_INTENSITY:
			if(live)
				self->input_->SetHapticIntensity(event->i0);
			return;
		case PSR_EVENT_TRIGGER_INTENSITY:
			if(live)
				self->input_->SetTriggerIntensity(event->i0);
			return;
		case PSR_EVENT_VIDEO_FEC_FAILURE:
			self->fecFailures_++;
			return;
		default:
			break;
	}

	CoreEvent copy;
	copy.type = event->type;
	copy.i0 = event->i0;
	copy.i1 = event->i1;
	if(event->text)
		copy.text = event->text;
	MainThread::Post([self, generation, copy = std::move(copy)] { self->OnCoreEvent(generation, copy); });
}

void StreamSession::OnCoreEvent(uint64_t generation, const CoreEvent &event)
{
	if(generation != generation_)
		return;
	switch(event.type)
	{
		case PSR_EVENT_CONNECTED:
			// (not after the user asked to stop: the end is on its way)
			if(phase_ == StreamPhase::Connecting || phase_ == StreamPhase::Reconnecting)
				OnConnected();
			break;
		case PSR_EVENT_QUIT:
			HandleEnd(event.i0, event.i1 != 0, event.text);
			break;
		case PSR_EVENT_LOGIN_PIN_REQUEST:
			if(phase_ == StreamPhase::Ending)
				break;
			// The passcode given at pairing answers the first request by itself. Should
			// the console refuse it, it asks again and the user is asked this time.
			if(event.i0 == 0 && !pinAutoSent_ && !request_.console.loginPin.empty())
			{
				pinAutoSent_ = true;
				const std::string &pin = request_.console.loginPin;
				if(WithSession([&pin](psr_session *session) { return psr_session_login_pin(session, pin.c_str()); }))
				{
					LogInfo("session", "Answered the console's passcode request with the one kept from pairing");
					break;
				}
			}
			pinIncorrect_ = event.i0 != 0;
			phase_ = StreamPhase::Pin;
			Changed();
			break;
		case PSR_EVENT_NICKNAME:
			if(callbacks_.nickname && !event.text.empty())
				callbacks_.nickname(request_.console.id, event.text);
			break;
		case PSR_EVENT_KEYBOARD_OPEN:
			keyboardOpen_ = true;
			keyboardText_ = event.text; // what the field already holds
			Changed();
			break;
		case PSR_EVENT_KEYBOARD_TEXT:
			keyboardText_ = event.text;
			Changed();
			break;
		case PSR_EVENT_KEYBOARD_CLOSE:
			keyboardOpen_ = false;
			Changed();
			break;
		case PSR_EVENT_CANT_DISPLAY:
			if(event.i0 != 0 && !cantDisplay_ && callbacks_.toast)
				callbacks_.toast("info", Tr("La console n'autorise pas l'affichage de cet écran à distance.",
											   "The console does not allow this screen to be shown remotely."));
			// No picture came while the console refused to show the screen: the watchdog
			// counts from now, not from the last picture before (it would take a
			// session without sound for a dead one at once).
			if(event.i0 == 0 && cantDisplay_)
				lastVideoMs_ = SteadyMs();
			cantDisplay_ = event.i0 != 0;
			break;
		default:
			break;
	}
}

// -------------------------------------------------------------------- commands

void StreamSession::SendPin(const std::string &pin)
{
	if(phase_ != StreamPhase::Pin)
		return;
	const bool sent = WithSession([&pin](psr_session *session) { return psr_session_login_pin(session, pin.c_str()); });
	if(!sent)
		LogWarn("session", "The login PIN could not be sent");
	phase_ = reconnecting_ ? StreamPhase::Reconnecting : StreamPhase::Connecting;
	Changed();
}

bool StreamSession::GoHome()
{
	return WithSession([](psr_session *session) { return psr_session_go_home(session); });
}

bool StreamSession::KeyboardSetText(const std::string &text)
{
	return WithSession([&text](psr_session *session) { return psr_session_keyboard_set_text(session, text.c_str()); });
}

bool StreamSession::KeyboardAccept()
{
	return WithSession([](psr_session *session) { return psr_session_keyboard_accept(session); });
}

bool StreamSession::KeyboardReject()
{
	return WithSession([](psr_session *session) { return psr_session_keyboard_reject(session); });
}

// ------------------------------------------------------------------------ tick

void StreamSession::Tick()
{
	const int64_t now = SteadyMs();
	switch(phase_)
	{
		case StreamPhase::Waking:
			TickWaking(now);
			break;

		case StreamPhase::Connecting:
		case StreamPhase::Reconnecting:
			if(retryAtMs_ != 0 && now >= retryAtMs_)
			{
				if(reconnecting_)
				{
					reconnectAttempt_++;
					LogInfo("session", "Reconnection attempt {} of {}", reconnectAttempt_, request_.reconnectAttempts);
					Changed();
				}
				BeginAttempt();
			}
			break;

		case StreamPhase::Streaming:
			TickStreaming(now);
			break;

		case StreamPhase::Ending:
			if(!stopSent_ && now >= stopAtMs_)
				RequestStop();
			if(now - endingSinceMs_ > kEndingTimeoutMs)
			{
				LogWarn("session", "The session did not confirm its end; closing it anyway");
				++generation_;
				liveGeneration_ = 0;
				ReleaseSessionAsync();
				Finish();
			}
			break;

		default:
			break;
	}
}

void StreamSession::TickStreaming(int64_t now)
{
	if(reconnecting_ && now - streamingSinceMs_ > kStableStreamMs)
	{
		reconnecting_ = false;
		reconnectAttempt_ = 0;
		Changed();
	}

	// Watchdog. The protocol can take a very long time to notice that the
	// network is gone; a frozen picture with no way out is the worst outcome.
	// Only what this session carries can be missed: with neither picture nor
	// sound asked for, nothing arrives by design and the protocol's own checks
	// are all there is.
	// (A screen the console refuses to show remotely sends no picture either: as
	// long as it says so, the picture is not expected.)
	const bool expectVideo = !request_.disableVideo && !cantDisplay_;
	const bool expectAudio = !request_.disableAudio;
	const int64_t lastVideo = expectVideo ? lastVideoMs_.load() : now;
	int64_t lastAny = now;
	if(expectVideo && expectAudio)
		lastAny = std::max(lastVideo, lastAudioMs_.load());
	else if(expectVideo)
		lastAny = lastVideo;
	else if(expectAudio)
		lastAny = lastAudioMs_.load();
	// Sound alone gets more patience than a picture that must come 60 times a second.
	const int64_t deadAfterMs = expectVideo ? kDeadConnectionMs : kDeadConnectionSoundOnlyMs;
	if(!watchdogTripped_)
	{
		if(now - lastAny > deadAfterMs)
		{
			LogWarn("session", "Nothing received for {} ms; treating the connection as lost", now - lastAny);
			watchdogTripped_ = true;
			lastIdrRequestMs_ = now;
			StopSessionAsync();
		}
		else if(expectVideo && now - lastVideo > kVideoStallMs && now - lastIdrRequestMs_ > 2000)
		{
			lastIdrRequestMs_ = now;
			if(now - lastVideo > kVideoLostMs)
			{
				// The keyframes asked for never came: the sound alone would keep this
				// frozen picture on screen for good. Same way out as above.
				LogWarn("session", "No picture for {} ms while the sound goes on; treating the connection as lost", now - lastVideo);
				watchdogTripped_ = true;
				StopSessionAsync();
			}
			else
			{
				// Sound still arrives but the picture is stuck: ask for a fresh keyframe.
				WithSession([](psr_session *session) { return psr_session_request_idr(session); });
			}
		}
	}
	else if(now - lastIdrRequestMs_ > 4000)
	{
		// The stop was not acknowledged either.
		HandleEnd(PSR_QUIT_STREAM_CONNECTION_UNKNOWN, true, "");
		return;
	}

	const VideoStreamInfo info = request_.disableVideo ? VideoStreamInfo{} : decoder_.Info();
	if(info.width > 0 && (!pushedHaveVideo_ || info.width != pushedVideo_.width || info.height != pushedVideo_.height
								|| info.hdr != pushedVideo_.hdr || info.tenBit != pushedVideo_.tenBit || info.hardware != pushedVideo_.hardware))
	{
		if(!pushedHaveVideo_ || info.width != pushedVideo_.width || info.height != pushedVideo_.height)
		{
			LogInfo("session", "Receiving {}x{} {}{} ({} decoding)", info.width, info.height, info.hevc ? "HEVC" : "H.264",
					info.tenBit ? (info.hdr ? " HDR, 10-bit" : " 10-bit") : "", info.hardware ? "GPU" : "CPU");
			if(!pushedHaveVideo_ && request_.tenBitSdr && !info.tenBit && callbacks_.toast)
			{
				// A PS5 sends 10 bits inside its HDR10 picture, which needs its HDR on:
				// one that sends 8 bits all the same is told about.
				callbacks_.toast("info", Tr("La PS5 envoie son image en 8 bits : pour le 10 bits, vérifie que le HDR est activé sur la console "
											"(Paramètres > Écran et vidéo > Sortie vidéo > HDR).",
											"The PS5 is sending 8-bit pictures: for 10 bits, check that HDR is turned on on the console "
											"(Settings > Screen and Video > Video Output > HDR)."));
			}
			if(info.height < request_.height && callbacks_.toast)
			{
				callbacks_.toast("info", std::string(Tr("La console envoie du ", "The console is sending ")) + std::to_string(info.height)
												 + Tr("p au lieu de la résolution demandée.", "p instead of the requested resolution."));
			}
		}
		pushedVideo_ = info;
		pushedHaveVideo_ = true;
		Changed();
	}

	if(now - lastStatsMs_ >= kStatsIntervalMs)
		EmitStats(now);
}

void StreamSession::EmitStats(int64_t now)
{
	const double elapsedSec = std::max(0.05, static_cast<double>(now - lastStatsMs_) / 1000.0);
	lastStatsMs_ = now;

	psr_session_stats core{};
	{
		std::lock_guard lock(sessionMutex_);
		if(session_)
			psr_session_get_stats(session_, &core);
	}
	const RenderStats render = request_.disableVideo ? RenderStats{} : renderer_->Stats();

	const double latencyMs = static_cast<double>(core.rtt_us) / 1000.0;
	const double lossPct = std::clamp(core.packet_loss * 100.0, 0.0, 100.0);
	const double jitterMs = arrivalJitterMs_.load();
	const double bitrate = std::max(0.0, core.measured_bitrate_mbps);

	const int32_t lostDelta = std::max(0, core.frames_lost_total - lastFramesLost_);
	lastFramesLost_ = core.frames_lost_total;
	const double lostPerSecond = static_cast<double>(lostDelta) / elapsedSec;

	double health = 100.0;
	health -= std::min(45.0, lossPct * 9.0);
	health -= std::min(25.0, std::max(0.0, jitterMs - 3.0) * 2.5);
	health -= std::min(20.0, std::max(0.0, latencyMs - 25.0) * 0.4);
	health -= std::min(25.0, lostPerSecond * 5.0);
	if(!request_.disableVideo && request_.fps > 0 && render.fps > 0.0 && now - streamingSinceMs_ > 3000)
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
			{ "framesLost", core.frames_lost_total },
			{ "framesDropped", render.framesDropped },
			{ "decodeMs", request_.disableVideo ? 0.0 : round1(decoder_.AverageDecodeMs()) },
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

} // namespace psr
