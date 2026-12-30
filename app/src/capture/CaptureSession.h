#pragma once

#include "capture/CaptureFormats.h"
#include "stream/StreamSession.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace psr {

enum class CaptureProblem;

/// Plays what comes into a capture card of this PC: any console, by its HDMI cable. Nothing
/// goes back to the console (its controller stays its own), and no network is involved; the
/// picture takes the same way as a stream's from there on (upscaling, frame generation, HUD).
///
/// Threads: the public methods and the state run on the main thread. A thread of its own
/// holds the card from its opening to its closing, looks after it (unplugged, silent) and
/// takes it back when it can. The card hands its pictures and its sound over on its own
/// threads. What they learn reaches the main thread through MainThread::Post, with the number
/// of the session it belongs to.
class CaptureSession final : public RemoteSession
{
public:
	CaptureSession(Renderer *renderer, AudioOutput *audio, InputHub *input);
	~CaptureSession() override;
	CaptureSession(const CaptureSession &) = delete;
	CaptureSession &operator=(const CaptureSession &) = delete;

	void SetCallbacks(Callbacks callbacks) override { callbacks_ = std::move(callbacks); }
	/// Each time the card is opened: what it offers, and what was chosen.
	using Opened = std::function<void(const std::string &consoleId, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen)>;
	void SetOpened(Opened opened) { opened_ = std::move(opened); }
	/// What the user changed while playing: the colours at once, the rest by taking the card
	/// again (the picture stops for a moment).
	void SetOptions(const CaptureOptions &options);

	void Start(StreamRequest request) override;
	void Stop(bool sleepConsole) override;
	void Abort() override;
	void Shutdown() override;
	void Tick() override;
	void ClearError() override;
	void OnConsoleStatus(const std::string &, ConsoleStatus) override {}
	void SendPin(const std::string &) override {}
	// (nothing can be asked of the console through a card)
	bool GoHome() override { return true; }
	bool KeyboardSetText(const std::string &) override { return false; }
	bool KeyboardAccept() override { return false; }
	bool KeyboardReject() override { return false; }

	StreamPhase Phase() const override { return phase_; }
	const StreamRequest &Request() const override { return request_; }
	StreamSnapshot Snapshot() const override;

private:
	struct Card;

	// ---- main thread
	void Changed();
	void OnOpened(uint64_t generation, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen);
	/// What the pictures really are: at the start, and whenever the card follows the console.
	void OnFormat(uint64_t generation, const CaptureFormat &format);
	void OnLive(uint64_t generation);
	void OnQuiet(uint64_t generation, int attempt);
	void OnSoundTrouble(uint64_t generation, bool refused);
	void OnEnded(uint64_t generation, CaptureProblem problem);
	/// The renderer and the sound are given back.
	void ReleaseOutputs();
	void Summarize();
	void LogFigures() const;
	void EmitStats(int64_t now);

	// ---- the thread that holds the card
	void Run(const std::shared_ptr<Card> &card);
	struct Held
	{
		bool live = false;   // a picture came
		bool steady = false; // and they kept coming
		std::string format;  // what was asked of the card
	};
	/// refused: formats the card gave nothing in (when it is left to choose).
	CaptureProblem Hold(const std::shared_ptr<Card> &card, bool &older, const std::vector<std::string> &refused, Held &held);

	Renderer *renderer_;
	AudioOutput *audio_;
	InputHub *input_;
	Callbacks callbacks_;
	Opened opened_;

	StreamRequest request_;
	StreamPhase phase_ = StreamPhase::Idle;
	uint64_t generation_ = 0;
	std::string errorCode_;
	std::string errorMessage_;
	int attempt_ = 0;
	CaptureFormat format_;
	std::vector<CaptureFormat> offered_;
	bool soundWithPictures_ = false;
	bool soundTroubleTold_ = false;
	int64_t startedAtEpochMs_ = 0;
	int64_t streamingSinceMs_ = 0;
	int64_t endingSinceMs_ = 0;
	int64_t lastStatsMs_ = 0;
	int64_t lastFiguresMs_ = 0;
	uint64_t lastReceived_ = 0;
	uint64_t lastMissing_ = 0;
	double sumLossPct_ = 0;
	int64_t statSamples_ = 0;
	VideoStreamInfo pushedVideo_;
	bool pushedHaveVideo_ = false;

	/// The card in use, shared with the threads around it.
	std::shared_ptr<Card> card_;
	/// It ends by itself once told to stop; the next one waits for it (a card opens once).
	std::thread thread_;
};

} // namespace psr
