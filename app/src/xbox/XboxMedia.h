#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

struct OpusDecoder;

namespace psr {

/// The fixed part of one RTP packet (RFC 3550), payload not copied.
struct RtpPacket
{
	bool marker = false;
	uint8_t payloadType = 0;
	uint16_t sequence = 0;
	uint32_t timestamp = 0;
	uint32_t ssrc = 0;
	const uint8_t *payload = nullptr;
	size_t payloadSize = 0;
};

namespace rtp {

/// False for anything that is not a well-formed RTP packet (RTCP included).
bool Parse(const uint8_t *data, size_t size, RtpPacket &out);
/// RTCP (payload types 192 to 223 in the second byte).
bool IsRtcp(const uint8_t *data, size_t size);

// RTCP messages a receiver sends (RFC 4585, RFC 3550, draft-alvestrand-rmcat-remb).
std::vector<uint8_t> Nack(uint32_t senderSsrc, uint32_t mediaSsrc, const std::vector<uint16_t> &missing);
std::vector<uint8_t> Pli(uint32_t senderSsrc, uint32_t mediaSsrc);
std::vector<uint8_t> Remb(uint32_t senderSsrc, uint32_t mediaSsrc, uint64_t bitsPerSecond);
std::vector<uint8_t> ReceiverReport(uint32_t senderSsrc, uint32_t mediaSsrc, uint8_t fractionLost, uint32_t cumulativeLost,
		uint32_t highestSequence, uint32_t jitter, uint32_t lastSr, uint32_t delaySinceLastSr);
/// The middle 32 bits of a sender report's NTP time, or 0 (not a sender report).
uint32_t SenderReportNtpMiddle(const uint8_t *data, size_t size, uint32_t &ssrc);

} // namespace rtp

/// Rebuilds the H.264 pictures of a WebRTC video stream from its RTP packets.
///
/// Packets are put back in order; a missing one is asked for again (NACK) and
/// waited for a moment. A picture that still misses a packet is not decoded:
/// the receiver waits for the next keyframe and asks for one, as a browser
/// does, rather than showing a picture smeared by references it does not have.
/// Retransmissions in an RTX stream (RFC 4588) are understood. Thread-safe.
class H264Receiver
{
public:
	struct Callbacks
	{
		/// One complete access unit, Annex-B (start codes), in decoding order.
		std::function<void(const uint8_t *data, size_t size, uint32_t rtpTimestamp, int64_t arrivalMs, bool keyframe)> unit;
		/// Sequence numbers to ask for again.
		std::function<void(uint32_t mediaSsrc, const std::vector<uint16_t> &missing)> nack;
		/// A keyframe is needed (asked at most every few hundred milliseconds).
		std::function<void(uint32_t mediaSsrc)> keyframe;
	};

	struct Stats
	{
		uint64_t packets = 0;
		uint64_t bytes = 0;
		uint64_t lost = 0;
		uint64_t expected = 0;
		uint64_t recovered = 0;
		uint64_t framesDropped = 0;
		uint64_t frames = 0;
		/// Interarrival jitter (RFC 3550), milliseconds.
		double jitterMs = 0;
		uint32_t highestSequence = 0;
		uint32_t ssrc = 0;
	};

	explicit H264Receiver(Callbacks callbacks) : callbacks_(std::move(callbacks)) {}

	/// From the negotiated description: which payload types carry H.264, and the
	/// RTX payload types with the one they repeat.
	void Configure(const std::set<int> &h264, const std::map<int, int> &rtx);
	void Push(const uint8_t *data, size_t size, int64_t nowMs);
	/// Gives up on packets that did not come in time. About every 5 ms.
	void Tick(int64_t nowMs);
	/// The stream restarts (a new session): forget everything.
	void Reset();
	/// Ask for a keyframe from outside (the decoder lost its footing).
	void RequestKeyframe(int64_t nowMs);
	Stats GetStats();

private:
	struct Stored
	{
		RtpPacket packet;
		std::vector<uint8_t> bytes;
		int64_t arrivalMs = 0;
	};

	void Accept(const RtpPacket &packet, std::vector<uint8_t> bytes, int64_t nowMs);
	void Drain(int64_t nowMs);
	void Process(const Stored &stored, int64_t nowMs);
	void Finish(int64_t nowMs);
	void LostBefore(uint64_t until, int64_t nowMs);
	void AskKeyframe(int64_t nowMs);

	Callbacks callbacks_;
	// Held by Push and Tick from before the state's lock until their callbacks are
	// done: the access units reach the decoder in their order even when the
	// network thread and the pump both have some (RequestKeyframe never takes it,
	// so the callbacks may call it).
	std::mutex deliverMutex_;
	std::mutex mutex_;
	std::set<int> h264_;
	std::map<int, int> rtx_;
	uint32_t ssrc_ = 0;
	bool started_ = false;
	uint64_t highest_ = 0;        // extended sequence number of the highest packet seen
	uint64_t expected_ = 0;       // next extended sequence number to hand on
	std::map<uint64_t, Stored> pending_;
	int64_t gapSinceMs_ = 0;
	uint64_t nackedUpTo_ = 0;
	// the access unit being assembled
	std::vector<uint8_t> unit_;
	bool unitOpen_ = false;
	bool unitBroken_ = false;
	bool unitKeyframe_ = false;
	bool fuOpen_ = false;
	uint32_t unitTimestamp_ = 0;
	int64_t unitArrivalMs_ = 0;
	bool needKeyframe_ = true;
	int64_t lastKeyframeAskMs_ = 0;
	// packets given up while no picture was open: the next picture misses its start
	bool brokenNext_ = false;
	/// The picture being put together had packets with data (not only padding).
	bool unitHadPayload_ = false;
	// the parameter sets were seen once: before that, a keyframe cannot be decoded
	bool haveSps_ = false;
	bool havePps_ = false;
	// jitter (RFC 3550, in 90 kHz units; the transit in 32-bit arithmetic, which
	// the timestamp's wrap leaves continuous)
	uint32_t transit_ = 0;
	bool haveTransit_ = false;
	double jitter_ = 0;
	Stats stats_;
};

/// The console's Opus sound, decoded to 48 kHz PCM. A missing packet is covered
/// by Opus' own concealment (or by the in-band FEC of the next one). Thread-safe.
class OpusReceiver
{
public:
	/// pcm: interleaved 16-bit samples, frames per channel.
	using Sink = std::function<void(const int16_t *pcm, size_t frames, int channels, int rate)>;

	explicit OpusReceiver(Sink sink) : sink_(std::move(sink)) {}
	~OpusReceiver();
	void Configure(const std::set<int> &opus, int channels);
	void Push(const uint8_t *data, size_t size);
	void Reset();
	uint64_t Packets() const { return packets_; }
	uint64_t Lost() const { return lost_; }

private:
	void Decode(const uint8_t *data, size_t size, bool fec);

	Sink sink_;
	std::mutex mutex_;
	OpusDecoder *decoder_ = nullptr;
	std::set<int> opus_;
	int channels_ = 2;
	bool started_ = false;
	uint16_t expected_ = 0;
	int lastFrameSize_ = 960;
	uint64_t packets_ = 0;
	uint64_t lost_ = 0;
	std::vector<int16_t> pcm_;
};

} // namespace psr
