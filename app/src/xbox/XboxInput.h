#pragma once

#include "psr_core.h"

#include <cstdint>
#include <vector>

namespace psr {

/// One controller as the console's "input" channel describes it.
struct XboxPad
{
	uint8_t index = 0;
	/// Nexus 0x0002, Menu 0x0004, View 0x0008, A 0x0010, B 0x0020, X 0x0040, Y 0x0080,
	/// D-pad up/down/left/right 0x0100/0x0200/0x0400/0x0800, LB 0x1000, RB 0x2000,
	/// left stick 0x4000, right stick 0x8000.
	uint16_t buttons = 0;
	/// Stick axes, -32767..32767, Y up positive.
	int16_t leftX = 0, leftY = 0, rightX = 0, rightY = 0;
	/// Triggers, 0..65535.
	uint16_t leftTrigger = 0, rightTrigger = 0;

	bool operator==(const XboxPad &) const = default;
};

/// What the console says about one picture it showed (frame timing feedback).
struct XboxFrameTiming
{
	uint32_t rtpTimestamp = 0;
	uint32_t arrivalMs = 0;
	uint32_t submittedMs = 0;
	uint32_t decodedMs = 0;
	uint32_t renderedMs = 0;
};

/// A rumble report from the console (input report type 128).
struct XboxRumble
{
	uint8_t pad = 0;
	/// Percent, 0..100.
	uint8_t left = 0, right = 0, leftTrigger = 0, rightTrigger = 0;
	uint16_t durationMs = 0;
	uint16_t delayMs = 0;
	uint8_t repeat = 0;
};

/// Builds the packets of the console's "input" data channel (protocol "1.0", as
/// the reference clients write it): a 14-byte header (report type bitmask,
/// sequence number, timestamp), then blocks of frame timings and controllers.
class XboxInputEncoder
{
public:
	/// The first packet once the channel is set up (report type 8, sequence 0).
	std::vector<uint8_t> ClientMetadata(double nowMs, uint8_t maxTouchPoints = 1);
	/// Controllers and frame timings; either list may be empty, not both.
	std::vector<uint8_t> Report(double nowMs, const std::vector<XboxPad> &pads, const std::vector<XboxFrameTiming> &timings);
	void Reset() { sequence_ = 0; }

private:
	uint32_t sequence_ = 0;
};

/// The pad a PlayStation-shaped state (what the input hub builds from every
/// controller, the keyboard and the mouse) stands for on an Xbox: cross A,
/// circle B, square X, triangle Y, Options Menu, Create / Share and the touchpad
/// click View, PS the Xbox button.
XboxPad XboxPadFrom(const psr_controller_state &state);

/// Reads a rumble report; false when the message is something else.
bool ParseXboxRumble(const uint8_t *data, size_t size, XboxRumble &out);

} // namespace psr
