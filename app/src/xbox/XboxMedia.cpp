#include "xbox/XboxMedia.h"

#include <opus.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace psr {

namespace {

// How long a missing packet is waited for (its retransmission) before the
// picture it belongs to is given up. A lost packet is rare on a local network
// and comes back within a few milliseconds when it is asked for again.
constexpr int64_t kWaitMs = 30;
// A keyframe is asked for at most this often while one is needed.
constexpr int64_t kKeyframeAskMs = 300;
constexpr uint8_t kStartCode[] = { 0, 0, 0, 1 };

void Put16(std::vector<uint8_t> &out, uint32_t value)
{
	out.push_back(static_cast<uint8_t>(value >> 8));
	out.push_back(static_cast<uint8_t>(value));
}

void Put32(std::vector<uint8_t> &out, uint32_t value)
{
	out.push_back(static_cast<uint8_t>(value >> 24));
	out.push_back(static_cast<uint8_t>(value >> 16));
	out.push_back(static_cast<uint8_t>(value >> 8));
	out.push_back(static_cast<uint8_t>(value));
}

uint16_t Read16(const uint8_t *p)
{
	return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

uint32_t Read32(const uint8_t *p)
{
	return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

} // namespace

// ------------------------------------------------------------------ RTP / RTCP

namespace rtp {

bool IsRtcp(const uint8_t *data, size_t size)
{
	return size >= 2 && (data[0] >> 6) == 2 && data[1] >= 192 && data[1] <= 223;
}

bool Parse(const uint8_t *data, size_t size, RtpPacket &out)
{
	if(size < 12 || (data[0] >> 6) != 2 || IsRtcp(data, size))
		return false;
	const bool padding = (data[0] & 0x20) != 0;
	const bool extension = (data[0] & 0x10) != 0;
	const size_t csrcs = data[0] & 0x0F;
	out.marker = (data[1] & 0x80) != 0;
	out.payloadType = data[1] & 0x7F;
	out.sequence = Read16(data + 2);
	out.timestamp = Read32(data + 4);
	out.ssrc = Read32(data + 8);
	size_t offset = 12 + 4 * csrcs;
	if(extension)
	{
		if(offset + 4 > size)
			return false;
		offset += 4 + 4 * static_cast<size_t>(Read16(data + offset + 2));
	}
	if(offset > size)
		return false;
	size_t payload = size - offset;
	if(padding)
	{
		const size_t pad = data[size - 1];
		if(pad == 0 || pad > payload)
			return false;
		payload -= pad;
	}
	out.payload = data + offset;
	out.payloadSize = payload;
	return true;
}

std::vector<uint8_t> Nack(uint32_t senderSsrc, uint32_t mediaSsrc, const std::vector<uint16_t> &missing)
{
	std::vector<std::pair<uint16_t, uint16_t>> fcis;
	for(size_t i = 0; i < missing.size();)
	{
		const uint16_t pid = missing[i];
		uint16_t blp = 0;
		size_t j = i + 1;
		for(; j < missing.size(); j++)
		{
			const uint16_t distance = static_cast<uint16_t>(missing[j] - pid);
			if(distance == 0 || distance > 16)
				break;
			blp |= static_cast<uint16_t>(1u << (distance - 1));
		}
		fcis.emplace_back(pid, blp);
		i = j;
	}
	std::vector<uint8_t> out;
	out.push_back(0x81); // V=2, FMT=1 (generic NACK)
	out.push_back(205);  // RTPFB
	Put16(out, static_cast<uint32_t>(2 + fcis.size()));
	Put32(out, senderSsrc);
	Put32(out, mediaSsrc);
	for(const auto &[pid, blp] : fcis)
	{
		Put16(out, pid);
		Put16(out, blp);
	}
	return out;
}

std::vector<uint8_t> Pli(uint32_t senderSsrc, uint32_t mediaSsrc)
{
	std::vector<uint8_t> out;
	out.push_back(0x81); // V=2, FMT=1 (picture loss indication)
	out.push_back(206);  // PSFB
	Put16(out, 2);
	Put32(out, senderSsrc);
	Put32(out, mediaSsrc);
	return out;
}

std::vector<uint8_t> Remb(uint32_t senderSsrc, uint32_t mediaSsrc, uint64_t bitsPerSecond)
{
	uint32_t exponent = 0;
	uint64_t mantissa = bitsPerSecond;
	while(mantissa > 0x3FFFF)
	{
		mantissa >>= 1;
		exponent++;
	}
	std::vector<uint8_t> out;
	out.push_back(0x8F); // V=2, FMT=15 (application layer feedback)
	out.push_back(206);  // PSFB
	Put16(out, 5);
	Put32(out, senderSsrc);
	Put32(out, 0);
	out.insert(out.end(), { 'R', 'E', 'M', 'B' });
	out.push_back(1); // one SSRC
	out.push_back(static_cast<uint8_t>((exponent << 2) | ((mantissa >> 16) & 0x03)));
	Put16(out, static_cast<uint32_t>(mantissa & 0xFFFF));
	Put32(out, mediaSsrc);
	return out;
}

std::vector<uint8_t> ReceiverReport(uint32_t senderSsrc, uint32_t mediaSsrc, uint8_t fractionLost, uint32_t cumulativeLost,
		uint32_t highestSequence, uint32_t jitter, uint32_t lastSr, uint32_t delaySinceLastSr)
{
	std::vector<uint8_t> out;
	out.push_back(0x81); // V=2, one report block
	out.push_back(201);  // RR
	Put16(out, 7);
	Put32(out, senderSsrc);
	Put32(out, mediaSsrc);
	Put32(out, (static_cast<uint32_t>(fractionLost) << 24) | (cumulativeLost & 0xFFFFFF));
	Put32(out, highestSequence);
	Put32(out, jitter);
	Put32(out, lastSr);
	Put32(out, delaySinceLastSr);
	return out;
}

uint32_t SenderReportNtpMiddle(const uint8_t *data, size_t size, uint32_t &ssrc)
{
	if(size < 20 || (data[0] >> 6) != 2 || data[1] != 200)
		return 0;
	ssrc = Read32(data + 4);
	return (Read32(data + 8) << 16) | (Read32(data + 12) >> 16);
}

} // namespace rtp

// ------------------------------------------------------------------ H.264

void H264Receiver::Configure(const std::set<int> &h264, const std::map<int, int> &rtx)
{
	std::lock_guard lock(mutex_);
	h264_ = h264;
	rtx_ = rtx;
}

void H264Receiver::Reset()
{
	std::lock_guard lock(mutex_);
	ssrc_ = 0;
	started_ = false;
	highest_ = expected_ = 0;
	pending_.clear();
	gapSinceMs_ = 0;
	nackedUpTo_ = 0;
	unit_.clear();
	unitOpen_ = unitBroken_ = unitKeyframe_ = fuOpen_ = false;
	needKeyframe_ = true;
	lastKeyframeAskMs_ = 0;
	brokenNext_ = haveSps_ = havePps_ = unitHadPayload_ = false;
	transit_ = 0;
	haveTransit_ = false;
	jitter_ = 0;
	stats_ = Stats{};
}

H264Receiver::Stats H264Receiver::GetStats()
{
	std::lock_guard lock(mutex_);
	Stats out = stats_;
	out.jitterMs = jitter_ / 90.0;
	out.highestSequence = static_cast<uint32_t>(highest_);
	out.ssrc = ssrc_;
	// (stats_.expected holds the first sequence number: the count is from there)
	out.expected = started_ ? highest_ - stats_.expected + 1 : 0;
	return out;
}

// Work done under the lock is handed to the callbacks after it is released:
// they decode and send packets, and may ask for a keyframe again.
namespace {
struct Outbox
{
	struct Unit
	{
		std::vector<uint8_t> data;
		uint32_t timestamp;
		int64_t arrivalMs;
		bool keyframe;
	};
	std::vector<Unit> units;
	std::vector<uint16_t> nack;
	uint32_t ssrc = 0;
	bool keyframe = false;
};
thread_local Outbox *tOutbox = nullptr;
} // namespace

void H264Receiver::Push(const uint8_t *data, size_t size, int64_t nowMs)
{
	RtpPacket packet;
	if(!rtp::Parse(data, size, packet))
		return;
	std::lock_guard deliver(deliverMutex_);
	Outbox outbox;
	{
		std::lock_guard lock(mutex_);
		tOutbox = &outbox;
		// A retransmission in its own stream (RTX): the original sequence number
		// leads the payload.
		std::vector<uint8_t> bytes;
		auto rtx = rtx_.find(packet.payloadType);
		if(rtx != rtx_.end())
		{
			// (a retransmission before the stream itself: nothing to repair yet)
			if(packet.payloadSize < 2 || !started_)
			{
				tOutbox = nullptr;
				return;
			}
			const uint16_t original = Read16(packet.payload);
			bytes.assign(packet.payload + 2, packet.payload + packet.payloadSize);
			packet.payloadType = static_cast<uint8_t>(rtx->second);
			packet.sequence = original;
			packet.ssrc = ssrc_;
		}
		else
		{
			if(!h264_.empty() && !h264_.count(packet.payloadType))
			{
				tOutbox = nullptr;
				return;
			}
			bytes.assign(packet.payload, packet.payload + packet.payloadSize);
		}
		Accept(packet, std::move(bytes), nowMs);
		tOutbox = nullptr;
	}
	for(auto &unit : outbox.units)
		if(callbacks_.unit)
			callbacks_.unit(unit.data.data(), unit.data.size(), unit.timestamp, unit.arrivalMs, unit.keyframe);
	if(!outbox.nack.empty() && callbacks_.nack)
		callbacks_.nack(outbox.ssrc, outbox.nack);
	if(outbox.keyframe && callbacks_.keyframe)
		callbacks_.keyframe(outbox.ssrc);
}

void H264Receiver::Tick(int64_t nowMs)
{
	std::lock_guard deliver(deliverMutex_);
	Outbox outbox;
	{
		std::lock_guard lock(mutex_);
		tOutbox = &outbox;
		Drain(nowMs);
		tOutbox = nullptr;
	}
	for(auto &unit : outbox.units)
		if(callbacks_.unit)
			callbacks_.unit(unit.data.data(), unit.data.size(), unit.timestamp, unit.arrivalMs, unit.keyframe);
	if(!outbox.nack.empty() && callbacks_.nack)
		callbacks_.nack(outbox.ssrc, outbox.nack);
	if(outbox.keyframe && callbacks_.keyframe)
		callbacks_.keyframe(outbox.ssrc);
}

void H264Receiver::RequestKeyframe(int64_t nowMs)
{
	Outbox outbox;
	{
		std::lock_guard lock(mutex_);
		tOutbox = &outbox;
		needKeyframe_ = true;
		AskKeyframe(nowMs);
		tOutbox = nullptr;
	}
	if(outbox.keyframe && callbacks_.keyframe)
		callbacks_.keyframe(outbox.ssrc);
}

void H264Receiver::Accept(const RtpPacket &packet, std::vector<uint8_t> bytes, int64_t nowMs)
{
	if(!started_)
	{
		started_ = true;
		ssrc_ = packet.ssrc;
		// (room below, for a packet that arrives late with a smaller number)
		highest_ = (uint64_t{ 1 } << 32) + packet.sequence;
		expected_ = highest_;
		stats_.expected = highest_;
		nackedUpTo_ = highest_;
	}
	if(packet.ssrc != ssrc_)
		return;
	const int16_t delta = static_cast<int16_t>(packet.sequence - static_cast<uint16_t>(highest_));
	const uint64_t extended = static_cast<uint64_t>(static_cast<int64_t>(highest_) + delta);
	if(extended > highest_)
		highest_ = extended;
	// Already handed on or given up: a duplicate, or a retransmission that came too late.
	if(extended < expected_ || pending_.count(extended))
		return;
	// One that was missing when the gap was asked for: repaired (resent in its own
	// stream or in the RTX one, or only late).
	const bool repaired = extended < nackedUpTo_;
	if(repaired)
		stats_.recovered++;

	// RFC 3550 jitter, from the arrival times in RTP units. Modulo 2^32, so the
	// timestamp's wrap is a step like any other; not for a repaired packet, whose
	// lateness is the repair's and not the network's.
	if(!repaired)
	{
		const uint32_t transit = static_cast<uint32_t>(nowMs * 90) - packet.timestamp;
		if(haveTransit_)
			jitter_ += (std::fabs(static_cast<double>(static_cast<int32_t>(transit - transit_))) - jitter_) / 16.0;
		transit_ = transit;
		haveTransit_ = true;
	}

	Stored stored;
	stored.packet = packet;
	stored.bytes = std::move(bytes);
	stored.packet.payload = nullptr;
	stored.packet.payloadSize = stored.bytes.size();
	stored.arrivalMs = nowMs;
	pending_.emplace(extended, std::move(stored));
	Drain(nowMs);
}

void H264Receiver::Drain(int64_t nowMs)
{
	while(!pending_.empty())
	{
		auto it = pending_.begin();
		if(it->first == expected_)
		{
			Process(it->second, nowMs);
			pending_.erase(it);
			expected_++;
			gapSinceMs_ = 0;
			continue;
		}
		// [expected_, first) are missing, and maybe more further up: every one not
		// asked for yet is asked for, once, then waited for a little. (What the cap
		// leaves out is asked for at the next call: nackedUpTo_ stops where it did.)
		if(gapSinceMs_ == 0)
			gapSinceMs_ = nowMs;
		const uint64_t top = pending_.rbegin()->first;
		if(tOutbox && top > nackedUpTo_)
		{
			uint64_t seq = std::max(expected_, nackedUpTo_);
			for(auto held = pending_.lower_bound(seq); seq < top && tOutbox->nack.size() < 64; seq++)
			{
				while(held != pending_.end() && held->first < seq)
					++held;
				if(held != pending_.end() && held->first == seq)
					continue;
				tOutbox->nack.push_back(static_cast<uint16_t>(seq));
			}
			tOutbox->ssrc = ssrc_;
			nackedUpTo_ = seq;
		}
		const bool giveUp = nowMs - gapSinceMs_ >= kWaitMs || pending_.size() > 512 || it->first - expected_ > 400;
		if(!giveUp)
			break;
		LostBefore(it->first, nowMs);
		gapSinceMs_ = 0;
	}
}

void H264Receiver::LostBefore(uint64_t until, int64_t nowMs)
{
	stats_.lost += until - expected_;
	expected_ = until;
	// Whatever picture the missing packets belonged to cannot be decoded, nor
	// the ones that refer to it: wait for a keyframe. With no picture open (the
	// last one ended with its marker), they were the start of the next one.
	if(unitOpen_)
		unitBroken_ = true;
	else
		brokenNext_ = true;
	needKeyframe_ = true;
	AskKeyframe(nowMs);
}

void H264Receiver::AskKeyframe(int64_t nowMs)
{
	if(nowMs - lastKeyframeAskMs_ < kKeyframeAskMs || !tOutbox)
		return;
	lastKeyframeAskMs_ = nowMs;
	tOutbox->keyframe = true;
	tOutbox->ssrc = ssrc_;
}

void H264Receiver::Process(const Stored &stored, int64_t nowMs)
{
	const RtpPacket &packet = stored.packet;
	const uint8_t *payload = stored.bytes.data();
	const size_t size = stored.bytes.size();
	stats_.packets++;
	stats_.bytes += size;

	// A picture that ended without its marker (sent without one, or lost with it).
	if(unitOpen_ && packet.timestamp != unitTimestamp_)
		Finish(nowMs);
	if(!unitOpen_)
	{
		unit_.clear();
		unitOpen_ = true;
		unitBroken_ = brokenNext_;
		brokenNext_ = false;
		unitKeyframe_ = false;
		unitHadPayload_ = false;
		fuOpen_ = false;
		unitTimestamp_ = packet.timestamp;
		unitArrivalMs_ = stored.arrivalMs;
	}
	if(size == 0)
	{
		if(packet.marker)
			Finish(nowMs);
		return;
	}
	// (a picture of its own, even when nothing of it can be used: its start lost)
	unitHadPayload_ = true;

	// (an IDR slice makes the picture a keyframe; the parameter sets are noted)
	auto noteNal = [this](int nalType) {
		if(nalType == 5)
			unitKeyframe_ = true;
		else if(nalType == 7)
			haveSps_ = true;
		else if(nalType == 8)
			havePps_ = true;
	};
	auto appendNal = [this, &noteNal](const uint8_t *nal, size_t length) {
		unit_.insert(unit_.end(), std::begin(kStartCode), std::end(kStartCode));
		unit_.insert(unit_.end(), nal, nal + length);
		noteNal(nal[0] & 0x1F);
	};
	const uint8_t type = payload[0] & 0x1F;
	if(type >= 1 && type <= 23)
		appendNal(payload, size);
	else if(type == 24)
	{
		// STAP-A: several small NAL units (the parameter sets before a keyframe).
		size_t i = 1;
		while(i + 2 <= size)
		{
			const size_t length = Read16(payload + i);
			i += 2;
			if(length == 0 || i + length > size)
			{
				unitBroken_ = true;
				break;
			}
			appendNal(payload + i, length);
			i += length;
		}
	}
	else if(type == 28)
	{
		// FU-A: one NAL unit cut into fragments.
		if(size < 2)
			unitBroken_ = true;
		else
		{
			const uint8_t header = payload[1];
			const bool start = (header & 0x80) != 0;
			const bool end = (header & 0x40) != 0;
			if(start)
			{
				unit_.insert(unit_.end(), std::begin(kStartCode), std::end(kStartCode));
				unit_.push_back(static_cast<uint8_t>((payload[0] & 0xE0) | (header & 0x1F)));
				noteNal(header & 0x1F);
				fuOpen_ = true;
			}
			if(!fuOpen_)
				unitBroken_ = true;
			else
				unit_.insert(unit_.end(), payload + 2, payload + size);
			if(end)
				fuOpen_ = false;
		}
	}
	else
		unitBroken_ = true; // STAP-B, MTAP, FU-B: not used by WebRTC senders

	if(packet.marker)
		Finish(nowMs);
}

void H264Receiver::Finish(int64_t nowMs)
{
	unitOpen_ = false;
	if(unit_.empty())
	{
		// Nothing but padding: what went missing belongs to the next picture. (A
		// picture whose start was lost is a picture of its own, gone: the next one
		// is whole, and a keyframe among them must not be thrown away; the wait for
		// a keyframe is already asked by the loss itself.)
		if(!unitHadPayload_)
			brokenNext_ = brokenNext_ || unitBroken_;
		return;
	}
	// A keyframe only gives the decoder a fresh start once it has had the parameter
	// sets: lost or reordered at the very start, another keyframe is asked for
	// (the decoder would silently show nothing, and nothing would ask again).
	const bool fresh = unitKeyframe_ && haveSps_ && havePps_;
	if(unitBroken_ || (needKeyframe_ && !fresh))
	{
		stats_.framesDropped++;
		needKeyframe_ = true;
		AskKeyframe(nowMs);
		return;
	}
	needKeyframe_ = false;
	stats_.frames++;
	if(tOutbox)
		tOutbox->units.push_back({ std::move(unit_), unitTimestamp_, unitArrivalMs_, unitKeyframe_ });
	unit_ = {};
}

// ------------------------------------------------------------------ Opus

OpusReceiver::~OpusReceiver()
{
	if(decoder_)
		opus_decoder_destroy(decoder_);
}

void OpusReceiver::Configure(const std::set<int> &opus, int channels)
{
	std::lock_guard lock(mutex_);
	opus_ = opus;
	channels_ = channels == 1 ? 1 : 2;
	if(decoder_)
		opus_decoder_destroy(decoder_);
	int error = 0;
	decoder_ = opus_decoder_create(48000, channels_, &error);
	if(error != OPUS_OK)
		decoder_ = nullptr;
	started_ = false;
}

void OpusReceiver::Reset()
{
	std::lock_guard lock(mutex_);
	started_ = false;
	packets_ = lost_ = 0;
	if(decoder_)
		opus_decoder_ctl(decoder_, OPUS_RESET_STATE);
}

void OpusReceiver::Push(const uint8_t *data, size_t size)
{
	RtpPacket packet;
	if(!rtp::Parse(data, size, packet))
		return;
	std::lock_guard lock(mutex_);
	if(!decoder_ || (!opus_.empty() && !opus_.count(packet.payloadType)))
		return;
	if(!started_)
	{
		started_ = true;
		expected_ = packet.sequence;
	}
	const int16_t delta = static_cast<int16_t>(packet.sequence - expected_);
	if(delta < 0)
		return; // late: its time has passed
	packets_++;
	if(delta > 0)
	{
		lost_ += static_cast<uint64_t>(delta);
		// A few missing packets: concealed (the last one from this packet's FEC).
		if(delta <= 8)
		{
			for(int i = 0; i < delta - 1; i++)
				Decode(nullptr, 0, false);
			Decode(packet.payload, packet.payloadSize, true);
		}
	}
	Decode(packet.payload, packet.payloadSize, false);
	expected_ = static_cast<uint16_t>(packet.sequence + 1);
}

void OpusReceiver::Decode(const uint8_t *data, size_t size, bool fec)
{
	int frameSize = lastFrameSize_;
	if(data && size > 0)
	{
		const int samples = opus_packet_get_nb_samples(data, static_cast<opus_int32>(size), 48000);
		if(samples > 0)
			frameSize = std::min(samples, 5760);
	}
	pcm_.resize(static_cast<size_t>(frameSize) * static_cast<size_t>(channels_));
	const int decoded = opus_decode(decoder_, data, data ? static_cast<opus_int32>(size) : 0, pcm_.data(), frameSize, fec ? 1 : 0);
	if(decoded <= 0)
		return;
	if(data && !fec)
		lastFrameSize_ = frameSize;
	if(sink_)
		sink_(pcm_.data(), static_cast<size_t>(decoded), channels_, 48000);
}

} // namespace psr
