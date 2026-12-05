#pragma once

#include "stream/StreamSession.h"
#include "stream/VideoDecoder.h"
#include "xbox/XboxInput.h"
#include "xbox/XboxMedia.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rtc {
class PeerConnection;
class DataChannel;
class Track;
} // namespace rtc

namespace psr {

/// Runs an Xbox remote play ("xHome") session: Microsoft's streaming servers
/// set it up (session, offer and answer, network candidates), then the picture,
/// the sound and the controls go through WebRTC directly between this PC and
/// the console, as with Microsoft's own web player. The picture goes through
/// the same decoder and renderer as a PlayStation stream (upscaling, frame
/// generation, HUD).
///
/// Threads: the public methods and the state run on the main thread; the
/// set-up and the keep-alive run on a control thread of their own; a pump
/// thread keeps time for the controls, the rumble and the receiver reports;
/// the network library calls back on its own threads. Everything they learn
/// reaches the main thread through MainThread::Post, tagged with the session it
/// belongs to.
class XboxSession final : public RemoteSession
{
public:
	XboxSession(D3DDevice *device, Renderer *renderer, AudioOutput *audio, InputHub *input);
	~XboxSession() override;
	XboxSession(const XboxSession &) = delete;
	XboxSession &operator=(const XboxSession &) = delete;

	void SetCallbacks(Callbacks callbacks) override { callbacks_ = std::move(callbacks); }
	void Start(StreamRequest request) override;
	void Stop(bool sleepConsole) override;
	void Abort() override;
	void Shutdown() override;
	void Tick() override;
	void ClearError() override;
	void OnConsoleStatus(const std::string &, ConsoleStatus) override {}
	void SendPin(const std::string &) override {}
	bool GoHome() override;
	bool KeyboardSetText(const std::string &text) override;
	bool KeyboardAccept() override;
	bool KeyboardReject() override;

	StreamPhase Phase() const override { return phase_; }
	const StreamRequest &Request() const override { return request_; }
	StreamSnapshot Snapshot() const override;

private:
	struct Link;

	// ---- main thread
	void SetPhase(StreamPhase phase);
	void Changed();
	void Fail(const std::string &code, const std::string &message, bool canRetry);
	void OnLive(uint64_t generation);
	void OnEnded(uint64_t generation, const std::string &code, const std::string &message);
	/// The session summary, once per session that showed something.
	void Summarize();
	void Finish();
	void EmitStats(int64_t now);
	void LogFigures() const;
	/// The renderer, the sound and the controls are given back (every way a session ends).
	void ReleaseOutputs();
	void StopThreads();

	// ---- control thread
	void ControlMain(std::shared_ptr<Link> link);

	D3DDevice *device_;
	Renderer *renderer_;
	AudioOutput *audio_;
	InputHub *input_;
	Callbacks callbacks_;

	StreamRequest request_;
	StreamPhase phase_ = StreamPhase::Idle;
	uint64_t generation_ = 0;
	std::string errorCode_;
	std::string errorMessage_;
	bool errorCanRetry_ = false;
	bool keyboardOpen_ = false;
	std::string keyboardText_;
	int64_t startedAtEpochMs_ = 0;
	int64_t streamingSinceMs_ = 0;
	int64_t endingSinceMs_ = 0;
	int64_t lastStatsMs_ = 0;
	int64_t lastFiguresMs_ = 0;
	uint64_t lastBytes_ = 0;
	uint64_t lastExpected_ = 0;
	uint64_t lastLost_ = 0;
	int64_t badSinceMs_ = 0;
	bool unstableReported_ = false;
	double sumLatencyMs_ = 0;
	double sumLossPct_ = 0;
	double sumBitrateMbps_ = 0;
	int64_t statSamples_ = 0;
	VideoStreamInfo pushedVideo_;
	bool pushedHaveVideo_ = false;

	/// The session in progress (shared with its threads, which may outlive a stop).
	std::shared_ptr<Link> link_;
	/// The one before, while its control thread still ends it: a new session on the
	/// same console cancels the sleep it may still be about to ask for.
	std::weak_ptr<Link> previous_;
	std::thread control_;
};

} // namespace psr
