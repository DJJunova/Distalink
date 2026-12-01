#include "xbox/XboxInput.h"

#include <algorithm>
#include <cstring>

namespace psr {

namespace {

enum : uint16_t
{
	kReportMetadata = 1,
	kReportGamepad = 2,
	kReportClientMetadata = 8,
	kReportServerMetadata = 16,
	kReportVibration = 128,
};

void PutU8(std::vector<uint8_t> &out, uint8_t value)
{
	out.push_back(value);
}

void PutU16(std::vector<uint8_t> &out, uint16_t value)
{
	out.push_back(static_cast<uint8_t>(value));
	out.push_back(static_cast<uint8_t>(value >> 8));
}

void PutU32(std::vector<uint8_t> &out, uint32_t value)
{
	for(int i = 0; i < 4; i++)
		out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

void PutF64(std::vector<uint8_t> &out, double value)
{
	uint8_t bytes[8];
	std::memcpy(bytes, &value, 8); // little-endian on Windows
	out.insert(out.end(), bytes, bytes + 8);
}

void Header(std::vector<uint8_t> &out, uint16_t type, uint32_t sequence, double nowMs)
{
	PutU16(out, type);
	PutU32(out, sequence);
	PutF64(out, nowMs);
}

int16_t Axis(int16_t value, bool invert)
{
	int v = invert ? -static_cast<int>(value) : value;
	return static_cast<int16_t>(std::clamp(v, -32767, 32767));
}

} // namespace

std::vector<uint8_t> XboxInputEncoder::ClientMetadata(double nowMs, uint8_t maxTouchPoints)
{
	std::vector<uint8_t> out;
	out.reserve(15);
	Header(out, kReportClientMetadata, 0, nowMs);
	PutU8(out, maxTouchPoints);
	return out;
}

std::vector<uint8_t> XboxInputEncoder::Report(double nowMs, const std::vector<XboxPad> &pads, const std::vector<XboxFrameTiming> &timings)
{
	uint16_t type = 0;
	if(!timings.empty())
		type |= kReportMetadata;
	if(!pads.empty())
		type |= kReportGamepad;
	std::vector<uint8_t> out;
	out.reserve(14 + 1 + 28 * timings.size() + 1 + 23 * pads.size());
	Header(out, type, ++sequence_, nowMs);
	if(!timings.empty())
	{
		PutU8(out, static_cast<uint8_t>(std::min<size_t>(timings.size(), 255)));
		const uint32_t now = static_cast<uint32_t>(nowMs);
		for(size_t i = 0; i < timings.size() && i < 255; i++)
		{
			const XboxFrameTiming &t = timings[i];
			PutU32(out, t.rtpTimestamp);
			PutU32(out, t.arrivalMs);
			PutU32(out, t.submittedMs);
			PutU32(out, t.decodedMs);
			PutU32(out, t.renderedMs);
			PutU32(out, now); // packet time
			PutU32(out, now); // "date now"
		}
	}
	if(!pads.empty())
	{
		PutU8(out, static_cast<uint8_t>(std::min<size_t>(pads.size(), 4)));
		for(size_t i = 0; i < pads.size() && i < 4; i++)
		{
			const XboxPad &pad = pads[i];
			PutU8(out, pad.index);
			PutU16(out, pad.buttons);
			PutU16(out, static_cast<uint16_t>(pad.leftX));
			PutU16(out, static_cast<uint16_t>(pad.leftY));
			PutU16(out, static_cast<uint16_t>(pad.rightX));
			PutU16(out, static_cast<uint16_t>(pad.rightY));
			PutU16(out, pad.leftTrigger);
			PutU16(out, pad.rightTrigger);
			PutU32(out, 0); // physicality, as the shipping reference client sends it
			PutU32(out, 0);
		}
	}
	return out;
}

XboxPad XboxPadFrom(const psr_controller_state &state)
{
	XboxPad pad;
	const uint32_t b = state.buttons;
	auto map = [&](uint32_t from, uint16_t to) {
		if(b & from)
			pad.buttons |= to;
	};
	map(PSR_BUTTON_PS, 0x0002);
	map(PSR_BUTTON_OPTIONS, 0x0004);
	map(PSR_BUTTON_SHARE, 0x0008);
	map(PSR_BUTTON_TOUCHPAD, 0x0008);
	map(PSR_BUTTON_CROSS, 0x0010);
	map(PSR_BUTTON_MOON, 0x0020);
	map(PSR_BUTTON_BOX, 0x0040);
	map(PSR_BUTTON_PYRAMID, 0x0080);
	map(PSR_BUTTON_DPAD_UP, 0x0100);
	map(PSR_BUTTON_DPAD_DOWN, 0x0200);
	map(PSR_BUTTON_DPAD_LEFT, 0x0400);
	map(PSR_BUTTON_DPAD_RIGHT, 0x0800);
	map(PSR_BUTTON_L1, 0x1000);
	map(PSR_BUTTON_R1, 0x2000);
	map(PSR_BUTTON_L3, 0x4000);
	map(PSR_BUTTON_R3, 0x8000);
	// The PlayStation side counts the vertical axes downwards; the Xbox upwards.
	pad.leftX = Axis(state.left_x, false);
	pad.leftY = Axis(state.left_y, true);
	pad.rightX = Axis(state.right_x, false);
	pad.rightY = Axis(state.right_y, true);
	pad.leftTrigger = static_cast<uint16_t>(state.l2 * 257);
	pad.rightTrigger = static_cast<uint16_t>(state.r2 * 257);
	return pad;
}

bool ParseXboxRumble(const uint8_t *data, size_t size, XboxRumble &out)
{
	// Input protocol 8 and later: a 16-bit report type, then 11 bytes.
	if(size < 13)
		return false;
	const uint16_t type = static_cast<uint16_t>(data[0] | (data[1] << 8));
	if(!(type & kReportVibration) || data[2] != 0) // FourMotorRumble only
		return false;
	out.pad = data[3];
	out.left = std::min<uint8_t>(data[4], 100);
	out.right = std::min<uint8_t>(data[5], 100);
	out.leftTrigger = std::min<uint8_t>(data[6], 100);
	out.rightTrigger = std::min<uint8_t>(data[7], 100);
	out.durationMs = static_cast<uint16_t>(data[8] | (data[9] << 8));
	out.delayMs = static_cast<uint16_t>(data[10] | (data[11] << 8));
	out.repeat = data[12];
	return true;
}

} // namespace psr
