#include "input/InputHub.h"

#include "util/Log.h"

#include <SDL3/SDL.h>
#include <wil/resource.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace psr {

namespace {

constexpr float kGravity = 9.80665f;
/// A trigger (0-255) is pulled past the first, and let go of under the second.
constexpr uint8_t kTriggerPulled = 128;
constexpr uint8_t kTriggerLeft = 64;
constexpr int kHapticPacketsPerRumble = 3;
constexpr int kHapticRumbleMinStrength = 100;
constexpr float kPs5TouchpadWidth = 1919.0f;
constexpr float kPs5TouchpadHeight = 1079.0f;
constexpr float kPs4TouchpadWidth = 1920.0f;
constexpr float kPs4TouchpadHeight = 942.0f;

/// Output report of a DualSense, as SDL's own driver lays it out.
struct DualSenseEffects
{
	Uint8 enableBits1;
	Uint8 enableBits2;
	Uint8 rumbleRight;
	Uint8 rumbleLeft;
	Uint8 headphoneVolume;
	Uint8 speakerVolume;
	Uint8 microphoneVolume;
	Uint8 audioEnableBits;
	Uint8 micLightMode;
	Uint8 audioMuteBits;
	Uint8 rightTriggerEffect[11];
	Uint8 leftTriggerEffect[11];
	Uint8 unknown1[6];
	Uint8 enableBits3;
	Uint8 unknown2[2];
	Uint8 ledAnim;
	Uint8 ledBrightness;
	Uint8 padLights;
	Uint8 ledRed;
	Uint8 ledGreen;
	Uint8 ledBlue;
};
static_assert(sizeof(DualSenseEffects) == 47, "DualSense effects report layout");

using BindKind = KeyBind::Kind;

constexpr uint16_t kScanEnter = 0x1C;
constexpr uint16_t kScanBackspace = 0x0E;

// Built-in keyboard layout, by key position (scan codes), so it is the same on
// AZERTY and QWERTY keyboards. Axis values index keyAxis_. The "keyboard.bindings"
// setting replaces it (its default in the schema describes the same layout).
const KeyBind kKeyBindings[] = {
	{ 0x11, BindKind::Axis, 2 }, // W position: left stick up
	{ 0x1F, BindKind::Axis, 3 }, // S: down
	{ 0x1E, BindKind::Axis, 0 }, // A position: left
	{ 0x20, BindKind::Axis, 1 }, // D: right
	{ 0x17, BindKind::Axis, 6 }, // I: right stick up
	{ 0x25, BindKind::Axis, 7 }, // K: down
	{ 0x24, BindKind::Axis, 4 }, // J: left
	{ 0x26, BindKind::Axis, 5 }, // L: right
	{ 0xE048, BindKind::Button, PSR_BUTTON_DPAD_UP },
	{ 0xE050, BindKind::Button, PSR_BUTTON_DPAD_DOWN },
	{ 0xE04B, BindKind::Button, PSR_BUTTON_DPAD_LEFT },
	{ 0xE04D, BindKind::Button, PSR_BUTTON_DPAD_RIGHT },
	{ 0x39, BindKind::Button, PSR_BUTTON_CROSS },   // Space
	{ kScanEnter, BindKind::Button, PSR_BUTTON_CROSS },
	{ kScanBackspace, BindKind::Button, PSR_BUTTON_MOON },
	{ 0x2D, BindKind::Button, PSR_BUTTON_MOON },    // X position
	{ 0x2E, BindKind::Button, PSR_BUTTON_BOX },     // C
	{ 0x2F, BindKind::Button, PSR_BUTTON_PYRAMID }, // V
	{ 0x10, BindKind::Button, PSR_BUTTON_L1 },      // Q position
	{ 0x12, BindKind::Button, PSR_BUTTON_R1 },      // E
	{ 0x2A, BindKind::L2, 0 },                      // left Shift
	{ 0x13, BindKind::R2, 0 },                      // R
	{ 0x2C, BindKind::Button, PSR_BUTTON_L3 },      // Z position
	{ 0x30, BindKind::Button, PSR_BUTTON_R3 },      // B
	{ 0x0F, BindKind::Button, PSR_BUTTON_OPTIONS }, // Tab
	{ 0x21, BindKind::Button, PSR_BUTTON_SHARE },   // F
	{ 0x14, BindKind::Button, PSR_BUTTON_TOUCHPAD } // T
};

/// The parts of the controller a key can play, as the settings name them.
const struct
{
	const char *name;
	BindKind kind;
	uint32_t value;
} kKeyActions[] = {
	{ "lsLeft", BindKind::Axis, 0 },
	{ "lsRight", BindKind::Axis, 1 },
	{ "lsUp", BindKind::Axis, 2 },
	{ "lsDown", BindKind::Axis, 3 },
	{ "rsLeft", BindKind::Axis, 4 },
	{ "rsRight", BindKind::Axis, 5 },
	{ "rsUp", BindKind::Axis, 6 },
	{ "rsDown", BindKind::Axis, 7 },
	{ "dpadUp", BindKind::Button, PSR_BUTTON_DPAD_UP },
	{ "dpadDown", BindKind::Button, PSR_BUTTON_DPAD_DOWN },
	{ "dpadLeft", BindKind::Button, PSR_BUTTON_DPAD_LEFT },
	{ "dpadRight", BindKind::Button, PSR_BUTTON_DPAD_RIGHT },
	{ "cross", BindKind::Button, PSR_BUTTON_CROSS },
	{ "circle", BindKind::Button, PSR_BUTTON_MOON },
	{ "square", BindKind::Button, PSR_BUTTON_BOX },
	{ "triangle", BindKind::Button, PSR_BUTTON_PYRAMID },
	{ "l1", BindKind::Button, PSR_BUTTON_L1 },
	{ "r1", BindKind::Button, PSR_BUTTON_R1 },
	{ "l2", BindKind::L2, 0 },
	{ "r2", BindKind::R2, 0 },
	{ "l3", BindKind::Button, PSR_BUTTON_L3 },
	{ "r3", BindKind::Button, PSR_BUTTON_R3 },
	{ "options", BindKind::Button, PSR_BUTTON_OPTIONS },
	{ "share", BindKind::Button, PSR_BUTTON_SHARE },
	{ "touchpad", BindKind::Button, PSR_BUTTON_TOUCHPAD },
	{ "ps", BindKind::Button, PSR_BUTTON_PS },
};

/// Scan code (set 1 make code, 0xE0xx when extended) of a key named the way
/// the interface names it: KeyboardEvent.code, which is a position on the
/// keyboard and not a character. 0 when unknown.
uint16_t ScanCodeOfKey(std::string_view code)
{
	static const struct
	{
		const char *code;
		uint16_t scan;
	} keys[] = {
		{ "Backquote", 0x29 },     { "Digit1", 0x02 },        { "Digit2", 0x03 },         { "Digit3", 0x04 },
		{ "Digit4", 0x05 },        { "Digit5", 0x06 },        { "Digit6", 0x07 },         { "Digit7", 0x08 },
		{ "Digit8", 0x09 },        { "Digit9", 0x0A },        { "Digit0", 0x0B },         { "Minus", 0x0C },
		{ "Equal", 0x0D },         { "Backspace", 0x0E },     { "Tab", 0x0F },            { "KeyQ", 0x10 },
		{ "KeyW", 0x11 },          { "KeyE", 0x12 },          { "KeyR", 0x13 },           { "KeyT", 0x14 },
		{ "KeyY", 0x15 },          { "KeyU", 0x16 },          { "KeyI", 0x17 },           { "KeyO", 0x18 },
		{ "KeyP", 0x19 },          { "BracketLeft", 0x1A },   { "BracketRight", 0x1B },   { "Enter", 0x1C },
		{ "ControlLeft", 0x1D },   { "KeyA", 0x1E },          { "KeyS", 0x1F },           { "KeyD", 0x20 },
		{ "KeyF", 0x21 },          { "KeyG", 0x22 },          { "KeyH", 0x23 },           { "KeyJ", 0x24 },
		{ "KeyK", 0x25 },          { "KeyL", 0x26 },          { "Semicolon", 0x27 },      { "Quote", 0x28 },
		{ "ShiftLeft", 0x2A },     { "Backslash", 0x2B },     { "KeyZ", 0x2C },           { "KeyX", 0x2D },
		{ "KeyC", 0x2E },          { "KeyV", 0x2F },          { "KeyB", 0x30 },           { "KeyN", 0x31 },
		{ "KeyM", 0x32 },          { "Comma", 0x33 },         { "Period", 0x34 },         { "Slash", 0x35 },
		{ "ShiftRight", 0x36 },    { "NumpadMultiply", 0x37 }, { "AltLeft", 0x38 },       { "Space", 0x39 },
		{ "CapsLock", 0x3A },      { "F1", 0x3B },            { "F2", 0x3C },             { "F3", 0x3D },
		{ "F4", 0x3E },            { "F5", 0x3F },            { "F6", 0x40 },             { "F7", 0x41 },
		{ "F8", 0x42 },            { "F9", 0x43 },            { "F10", 0x44 },            { "Numpad7", 0x47 },
		{ "Numpad8", 0x48 },       { "Numpad9", 0x49 },       { "NumpadSubtract", 0x4A }, { "Numpad4", 0x4B },
		{ "Numpad5", 0x4C },       { "Numpad6", 0x4D },       { "NumpadAdd", 0x4E },      { "Numpad1", 0x4F },
		{ "Numpad2", 0x50 },       { "Numpad3", 0x51 },       { "Numpad0", 0x52 },        { "NumpadDecimal", 0x53 },
		{ "IntlBackslash", 0x56 }, { "F11", 0x57 },           { "F12", 0x58 },            { "NumpadEnter", 0xE01C },
		{ "ControlRight", 0xE01D }, { "NumpadDivide", 0xE035 }, { "AltRight", 0xE038 },   { "Home", 0xE047 },
		{ "ArrowUp", 0xE048 },     { "PageUp", 0xE049 },      { "ArrowLeft", 0xE04B },    { "ArrowRight", 0xE04D },
		{ "End", 0xE04F },         { "ArrowDown", 0xE050 },   { "PageDown", 0xE051 },     { "Insert", 0xE052 },
		{ "Delete", 0xE053 },
	};
	for(const auto &key : keys)
	{
		if(code == key.code)
			return key.scan;
	}
	return 0;
}

int64_t NowMs()
{
	return static_cast<int64_t>(GetTickCount64());
}

int16_t ToAxis(float value)
{
	value = std::clamp(value, -1.0f, 1.0f);
	return static_cast<int16_t>(std::lround(value * 32767.0f));
}

void ShapeStick(int16_t rawX, int16_t rawY, int deadzonePercent, const std::string &curve, float &x, float &y)
{
	const float fx = std::clamp(rawX / 32767.0f, -1.0f, 1.0f);
	const float fy = std::clamp(rawY / 32767.0f, -1.0f, 1.0f);
	const float magnitude = std::sqrt(fx * fx + fy * fy);
	const float deadzone = std::clamp(deadzonePercent, 0, 90) / 100.0f;
	if(magnitude <= deadzone || magnitude < 1e-6f)
	{
		x = y = 0.0f;
		return;
	}
	// Rescale so the output still starts at zero right outside the dead zone.
	float scaled = std::min(1.0f, (magnitude - deadzone) / (1.0f - deadzone));
	if(curve == "precise")
		scaled = std::pow(scaled, 1.6f);
	else if(curve == "fast")
		scaled = std::pow(scaled, 0.7f);
	x = fx / magnitude * scaled;
	y = fy / magnitude * scaled;
}

uint8_t ShapeTrigger(uint8_t raw, int deadzonePercent)
{
	const int deadzone = std::clamp(deadzonePercent, 0, 90) * 255 / 100;
	if(raw <= deadzone)
		return 0;
	return static_cast<uint8_t>((raw - deadzone) * 255 / (255 - deadzone));
}

uint32_t ButtonBit(Uint8 button)
{
	switch(button)
	{
		case SDL_GAMEPAD_BUTTON_SOUTH:
			return PSR_BUTTON_CROSS;
		case SDL_GAMEPAD_BUTTON_EAST:
			return PSR_BUTTON_MOON;
		case SDL_GAMEPAD_BUTTON_WEST:
			return PSR_BUTTON_BOX;
		case SDL_GAMEPAD_BUTTON_NORTH:
			return PSR_BUTTON_PYRAMID;
		case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
			return PSR_BUTTON_DPAD_LEFT;
		case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
			return PSR_BUTTON_DPAD_RIGHT;
		case SDL_GAMEPAD_BUTTON_DPAD_UP:
			return PSR_BUTTON_DPAD_UP;
		case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
			return PSR_BUTTON_DPAD_DOWN;
		case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
			return PSR_BUTTON_L1;
		case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
			return PSR_BUTTON_R1;
		case SDL_GAMEPAD_BUTTON_LEFT_STICK:
			return PSR_BUTTON_L3;
		case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
			return PSR_BUTTON_R3;
		case SDL_GAMEPAD_BUTTON_START:
			return PSR_BUTTON_OPTIONS;
		case SDL_GAMEPAD_BUTTON_BACK:
			return PSR_BUTTON_SHARE;
		case SDL_GAMEPAD_BUTTON_GUIDE:
			return PSR_BUTTON_PS;
		case SDL_GAMEPAD_BUTTON_TOUCHPAD:
			return PSR_BUTTON_TOUCHPAD;
		default:
			return 0;
	}
}

/// A physical button as the "input.remap" setting names it, or -1.
int PadButtonOfName(std::string_view name)
{
	static const struct
	{
		const char *name;
		int button;
	} buttons[] = {
		{ "cross", SDL_GAMEPAD_BUTTON_SOUTH },         { "circle", SDL_GAMEPAD_BUTTON_EAST },
		{ "square", SDL_GAMEPAD_BUTTON_WEST },         { "triangle", SDL_GAMEPAD_BUTTON_NORTH },
		{ "dpadUp", SDL_GAMEPAD_BUTTON_DPAD_UP },      { "dpadDown", SDL_GAMEPAD_BUTTON_DPAD_DOWN },
		{ "dpadLeft", SDL_GAMEPAD_BUTTON_DPAD_LEFT },  { "dpadRight", SDL_GAMEPAD_BUTTON_DPAD_RIGHT },
		{ "l1", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER },    { "r1", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER },
		{ "l3", SDL_GAMEPAD_BUTTON_LEFT_STICK },       { "r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK },
		{ "options", SDL_GAMEPAD_BUTTON_START },       { "share", SDL_GAMEPAD_BUTTON_BACK },
		{ "ps", SDL_GAMEPAD_BUTTON_GUIDE },            { "touchpad", SDL_GAMEPAD_BUTTON_TOUCHPAD },
		{ "paddle1", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 }, { "paddle2", SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 },
		{ "paddle3", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2 }, { "paddle4", SDL_GAMEPAD_BUTTON_LEFT_PADDLE2 },
		{ "misc1", SDL_GAMEPAD_BUTTON_MISC1 },
	};
	for(const auto &entry : buttons)
	{
		if(name == entry.name)
			return entry.button;
	}
	return -1;
}

/// What a remapped button sends, as the "input.remap" setting names it.
bool PadTargetOfName(std::string_view name, uint32_t &bits)
{
	static const struct
	{
		const char *name;
		uint32_t bits;
	} targets[] = {
		{ "cross", PSR_BUTTON_CROSS },         { "circle", PSR_BUTTON_MOON },          { "square", PSR_BUTTON_BOX },
		{ "triangle", PSR_BUTTON_PYRAMID },    { "dpadUp", PSR_BUTTON_DPAD_UP },       { "dpadDown", PSR_BUTTON_DPAD_DOWN },
		{ "dpadLeft", PSR_BUTTON_DPAD_LEFT },  { "dpadRight", PSR_BUTTON_DPAD_RIGHT }, { "l1", PSR_BUTTON_L1 },
		{ "r1", PSR_BUTTON_R1 },               { "l2", kPadL2 },                       { "r2", kPadR2 },
		{ "l3", PSR_BUTTON_L3 },               { "r3", PSR_BUTTON_R3 },                { "options", PSR_BUTTON_OPTIONS },
		{ "share", PSR_BUTTON_SHARE },         { "ps", PSR_BUTTON_PS },                { "touchpad", PSR_BUTTON_TOUCHPAD },
		{ "none", 0 },
	};
	for(const auto &entry : targets)
	{
		if(name == entry.name)
		{
			bits = entry.bits;
			return true;
		}
	}
	return false;
}

constexpr uint32_t kDpadMask = PSR_BUTTON_DPAD_LEFT | PSR_BUTTON_DPAD_RIGHT | PSR_BUTTON_DPAD_UP | PSR_BUTTON_DPAD_DOWN;
/// Buttons that take part in a controller shortcut: the D-pad combination only
/// counts when none of the others is held with it.
constexpr uint32_t kChordButtons = PSR_BUTTON_L1 | PSR_BUTTON_R1 | PSR_BUTTON_L3 | PSR_BUTTON_R3 | PSR_BUTTON_SHARE | PSR_BUTTON_OPTIONS;
constexpr int64_t kDpadChordHoldMs = 350;
/// A swipe ends this long after the D-pad is released.
constexpr int64_t kDpadTouchReleaseMs = 80;

// SDL has no window here. Asynchronous events can interrupt the wait, while
// drivers such as HIDAPI still need the input thread to pump their reports.
struct InputWakeSignal
{
	DWORD inputThread;
	HANDLE event;
};

bool SDLCALL SignalInputThread(void *context, SDL_Event *)
{
	const auto &wake = *static_cast<const InputWakeSignal *>(context);
	if(GetCurrentThreadId() != wake.inputThread)
		SetEvent(wake.event);
	return true;
}

bool WaitForStreamEvent(SDL_Event &event, HANDLE wake, HANDLE timer, bool pollPad)
{
	LARGE_INTEGER due;
	due.QuadPart = pollPad ? -2500 : -40000; // 250 us with a gamepad, 4 ms for timed actions alone
	if(wake && timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
	{
		const HANDLE handles[] = { wake, timer };
		if(WaitForMultipleObjects(2, handles, FALSE, INFINITE) < WAIT_OBJECT_0 + 2)
			return SDL_PollEvent(&event);
	}
	return SDL_WaitEventTimeout(&event, 1);
}

} // namespace

std::array<uint32_t, 32> DefaultPadRemap()
{
	std::array<uint32_t, 32> map{};
	for(size_t button = 0; button < map.size(); button++)
		map[button] = ButtonBit(static_cast<Uint8>(button));
	return map;
}

struct InputHub::Pad
{
	SDL_JoystickID id = 0;
	SDL_Gamepad *gamepad = nullptr;
	std::string name;
	bool dualsense = false;
	bool edge = false;
	bool dualshock4 = false;
	Uint16 firmware = 0;
	bool hasRumble = false;
	bool hasLed = false;
	bool hasTouchpad = false;
	bool hasMotion = false;
	bool nintendoLabels = false;
	/// Buttons held, one bit per SDL button number (what they send is decided
	/// when the state is built, so a remapping applies at once).
	uint32_t physical = 0;
	/// Those of them the game does not get: they were pressed for the interface, and are
	/// still held (see SetNavEnabled).
	uint32_t withheld = 0;
	bool withheldL2 = false, withheldR2 = false;
	int16_t axis[4] = {};
	uint8_t l2 = 0;
	uint8_t r2 = 0;
	struct Finger
	{
		bool down = false;
		float x = 0;
		float y = 0;
		int8_t id = -1;
	} fingers[2];
	psr_motion *motion = nullptr;
	float gyro[3] = {};
	float accel[3] = {};
	int64_t rumbleTestUntilMs = 0;
};

InputHub::InputHub() = default;

InputHub::~InputHub()
{
	Stop();
}

bool InputHub::Start(bool wait)
{
	if(running_)
		return true;
	{
		std::lock_guard lock(mutex_);
		over_ = false;
	}
	running_ = true;
	ready_ = false;
	thread_ = std::thread([this] { ThreadMain(); });
	if(!wait)
		return true;
	const ULONGLONG deadline = GetTickCount64() + 5000;
	while(!ready_ && running_ && GetTickCount64() < deadline)
		Sleep(1);
	return ready_;
}

void InputHub::Stop()
{
	if(!thread_.joinable())
		return;
	{
		std::lock_guard lock(mutex_);
		running_ = false;
		over_ = true;
	}
	Wake();
	thread_.join();
}

void InputHub::Wake()
{
	if(ready_ && wakeEvent_)
	{
		SDL_Event event{};
		event.type = wakeEvent_;
		SDL_PushEvent(&event);
	}
	idleWake_.notify_one();
}

void InputHub::Post(std::function<void()> task)
{
	{
		std::lock_guard lock(mutex_);
		// (SDL could not start, or the thread is gone: nothing would ever run them. What is
		// asked before it starts waits for it.)
		if(over_)
			return;
		tasks_.push_back(std::move(task));
	}
	Wake();
}

void InputHub::SetTuning(const InputTuning &tuning)
{
	{
		std::lock_guard lock(mutex_);
		const bool keysChanged = tuning.keys != tuning_.keys;
		tuning_ = tuning;
		// A key whose role just changed must not stay "held"; and what the mouse
		// buttons send depends on the mouse's role.
		if(keysChanged)
			heldKeys_.clear();
		RecomputeKeyStateLocked();
	}
	Post([this] {
		{
			std::lock_guard lock(mutex_);
			live_ = tuning_;
		}
		if(!std::exchange(tuned_, true))
			LogInfo("input", "Controller settings in use");
		// Adaptive triggers switched off while a game holds an effect: the console's
		// own "off" would be ignored from now on, so the effect is cleared here.
		if(liveTriggerEffects_ && !live_.triggerEffects)
		{
			const uint8_t clear[10] = {};
			for(Pad *pad : pads_)
			{
				if(pad->dualsense || pad->edge)
					SendTriggerEffects(*pad, 0x05, clear, 0x05, clear);
			}
		}
		liveTriggerEffects_ = live_.triggerEffects;
		dirty_ = true;
	});
}

void InputHub::ApplyKeyBindings(const json &map, InputTuning &tuning)
{
	tuning.keys.clear();
	if(!map.is_object())
		return; // the built-in layout
	for(const auto &action : kKeyActions)
	{
		const uint16_t scan = ScanCodeOfKey(JsonString(map, action.name));
		if(scan != 0)
			tuning.keys.push_back(KeyBind{ scan, action.kind, action.value });
	}
	// Enter and Backspace keep confirming and cancelling unless they were given another role.
	const auto used = [&tuning](uint16_t scan) {
		return std::any_of(tuning.keys.begin(), tuning.keys.end(), [scan](const KeyBind &key) { return key.scan == scan; });
	};
	if(!used(kScanEnter))
		tuning.keys.push_back(KeyBind{ kScanEnter, BindKind::Button, PSR_BUTTON_CROSS });
	if(!used(kScanBackspace))
		tuning.keys.push_back(KeyBind{ kScanBackspace, BindKind::Button, PSR_BUTTON_MOON });
}

void InputHub::ApplyPadRemap(const json &map, InputTuning &tuning)
{
	tuning.remap = DefaultPadRemap();
	tuning.remapL2 = kPadL2;
	tuning.remapR2 = kPadR2;
	if(!map.is_object())
		return;
	for(auto it = map.begin(); it != map.end(); ++it)
	{
		uint32_t target = 0;
		if(!it->is_string() || !PadTargetOfName(it->get<std::string>(), target))
			continue;
		if(it.key() == "l2")
			tuning.remapL2 = target;
		else if(it.key() == "r2")
			tuning.remapR2 = target;
		else if(const int button = PadButtonOfName(it.key()); button >= 0 && button < static_cast<int>(tuning.remap.size()))
			tuning.remap[static_cast<size_t>(button)] = target;
	}
}

uint32_t InputHub::ChordMask(const std::string &preset)
{
	if(preset == "l1r1l3r3")
		return PSR_BUTTON_L1 | PSR_BUTTON_R1 | PSR_BUTTON_L3 | PSR_BUTTON_R3;
	if(preset == "l3r3")
		return PSR_BUTTON_L3 | PSR_BUTTON_R3;
	if(preset == "l1r1")
		return PSR_BUTTON_L1 | PSR_BUTTON_R1;
	if(preset == "shareOptions")
		return PSR_BUTTON_SHARE | PSR_BUTTON_OPTIONS;
	return 0;
}

void InputHub::SetStateSink(StateSink sink)
{
	const bool streaming = sink != nullptr;
	{
		std::lock_guard lock(mutex_);
		sink_ = std::move(sink);
		// A button the interface was holding does not outlive the stream.
		heldButtons_ = 0;
	}
	Post([this, streaming] {
		haveSink_ = streaming;
		// Every stream starts with the D-pad in its normal role.
		dpadSwipeMode_ = false;
		dpadChordSinceMs_ = 0;
		dpadChordFired_ = false;
		dpadTouchId_ = -1;
		dpadTouchEndAtMs_ = 0;
		haveLastState_ = false;
		dirty_ = true;
	});
}

void InputHub::SetPs5(bool ps5)
{
	std::lock_guard lock(mutex_);
	ps5_ = ps5;
}

void InputHub::SetGameInputEnabled(bool controllers, bool keyboardMouse)
{
	bool releaseKeys = false;
	{
		std::lock_guard lock(mutex_);
		releaseKeys = keyboardMouseEnabled_ && !keyboardMouse;
		controllersEnabled_ = controllers;
		keyboardMouseEnabled_ = keyboardMouse;
	}
	padsReachGame_.store(controllers, std::memory_order_relaxed);
	if(releaseKeys)
		ReleaseKeyboardAndMouse();
	Post([this] { dirty_ = true; });
}

void InputHub::SetTestSink(std::function<void(const json &)> sink)
{
	{
		std::lock_guard lock(mutex_);
		testSink_ = std::move(sink);
	}
	Wake();
}

void InputHub::SetControllersChanged(std::function<void()> callback)
{
	std::lock_guard lock(mutex_);
	controllersChanged_ = std::move(callback);
}

void InputHub::SetAudioOutputsChanged(std::function<void()> callback)
{
	std::lock_guard lock(mutex_);
	audioOutputsChanged_ = std::move(callback);
}

void InputHub::SetMicButton(std::function<void()> callback)
{
	std::lock_guard lock(mutex_);
	micButton_ = std::move(callback);
}

void InputHub::SetMenuChord(std::function<void()> callback)
{
	std::lock_guard lock(mutex_);
	menuChord_ = std::move(callback);
}

void InputHub::SetDpadTouchChanged(std::function<void(bool)> callback)
{
	std::lock_guard lock(mutex_);
	dpadTouchChanged_ = std::move(callback);
}

void InputHub::SetNavSink(NavSink sink)
{
	std::lock_guard lock(mutex_);
	navSink_ = std::move(sink);
}

void InputHub::SetNavEnabled(bool enabled)
{
	{
		std::lock_guard lock(mutex_);
		if(navEnabled_ == enabled)
			return;
		navEnabled_ = enabled;
	}
	Wake();
	idleWake_.notify_all();
}

void InputHub::SetHomePressed(std::function<void()> callback)
{
	std::lock_guard lock(mutex_);
	homePressed_ = std::move(callback);
}

void InputHub::SetRumbleSink(RumbleSink sink)
{
	{
		std::lock_guard lock(mutex_);
		rumbleSink_ = std::move(sink);
	}
	// Whoever starts listening is told where things stand.
	Post([this] {
		toldRumble_[0] = toldRumble_[1] = -1.0f;
		NotifyRumble();
	});
}

int64_t InputHub::LastGameInputMs() const
{
	return std::max(lastPadInputMs_.load(std::memory_order_relaxed), lastKbmInputMs_.load(std::memory_order_relaxed));
}

std::vector<ControllerInfo> InputHub::Controllers()
{
	std::lock_guard lock(mutex_);
	return infos_;
}

// ------------------------------------------------------------ console feedback

uint8_t InputHub::DualSenseIntensityByte() const
{
	// High nibble: adaptive triggers, low nibble: haptics / rumble.
	uint8_t trigger = 0x00;
	switch(triggerIntensity_)
	{
		case PSR_INTENSITY_OFF:
			trigger = 0xF0;
			break;
		case PSR_INTENSITY_MEDIUM:
			trigger = 0x60;
			break;
		case PSR_INTENSITY_WEAK:
			trigger = 0x90;
			break;
		default:
			break;
	}
	uint8_t rumble = 0x00;
	switch(hapticIntensity_)
	{
		case PSR_INTENSITY_OFF:
			rumble = 0x0F;
			break;
		case PSR_INTENSITY_MEDIUM:
			rumble = 0x02;
			break;
		case PSR_INTENSITY_WEAK:
			rumble = 0x03;
			break;
		default:
			break;
	}
	return static_cast<uint8_t>(trigger | rumble);
}

void InputHub::SendDualSenseRumble(Pad &pad, uint8_t left, uint8_t right)
{
	DualSenseEffects state{};
	// Older controller firmware takes the legacy rumble bits at half scale.
	if(!pad.edge && pad.firmware != 0 && pad.firmware < 0x0224)
	{
		state.enableBits1 |= 0x01;
		state.rumbleLeft = static_cast<Uint8>(left >> 1);
		state.rumbleRight = static_cast<Uint8>(right >> 1);
	}
	else
	{
		state.enableBits3 |= 0x04;
		state.rumbleLeft = left;
		state.rumbleRight = right;
	}
	state.unknown1[4] = DualSenseIntensityByte();
	state.enableBits2 |= 0x40;
	state.enableBits1 |= 0x02;
	SDL_SendGamepadEffect(pad.gamepad, &state, sizeof(state));
}

void InputHub::SendTriggerEffects(Pad &pad, uint8_t typeLeft, const uint8_t *left, uint8_t typeRight, const uint8_t *right)
{
	DualSenseEffects state{};
	state.unknown1[4] = DualSenseIntensityByte();
	state.enableBits2 |= 0x40;
	state.enableBits1 |= 0x04 /* left trigger */ | 0x08 /* right trigger */;
	state.leftTriggerEffect[0] = typeLeft;
	std::memcpy(state.leftTriggerEffect + 1, left, 10);
	state.rightTriggerEffect[0] = typeRight;
	std::memcpy(state.rightTriggerEffect + 1, right, 10);
	SDL_SendGamepadEffect(pad.gamepad, &state, sizeof(state));
}

void InputHub::ApplyRumble(Pad &pad, uint16_t low, uint16_t high)
{
	if(pad.dualsense || pad.edge)
		SendDualSenseRumble(pad, static_cast<uint8_t>(low >> 8), static_cast<uint8_t>(high >> 8));
	else if(pad.hasRumble)
		SDL_RumbleGamepad(pad.gamepad, low, high, 5000);
}

/// A controller the player is holding is rendering the vibrations: one that can
/// vibrate is connected, vibrations are not turned off, and the last thing the
/// player touched was a controller rather than the keyboard or the mouse.
bool InputHub::RumbleFelt() const
{
	if(live_.rumblePercent <= 0)
		return false;
	const bool capable = std::any_of(pads_.begin(), pads_.end(), [](const Pad *pad) { return pad->hasRumble || pad->dualsense || pad->edge; });
	if(!capable)
		return false;
	return lastPadInputMs_.load(std::memory_order_relaxed) >= lastKbmInputMs_.load(std::memory_order_relaxed);
}

void InputHub::NotifyRumble()
{
	const float left = std::clamp(std::max(consoleRumble_[0], hapticLevel_), 0.0f, 1.0f);
	const float right = std::clamp(std::max(consoleRumble_[1], hapticLevel_), 0.0f, 1.0f);
	const bool felt = RumbleFelt();
	if(left == toldRumble_[0] && right == toldRumble_[1] && felt == toldFelt_)
		return;
	toldRumble_[0] = left;
	toldRumble_[1] = right;
	toldFelt_ = felt;
	RumbleSink sink;
	{
		std::lock_guard lock(mutex_);
		sink = rumbleSink_;
	}
	if(sink)
		sink(left, right, felt);
}

void InputHub::Rumble(uint8_t left, uint8_t right)
{
	Post([this, left, right] {
		// (told to whoever shows or watches the vibrations, controller or not)
		const bool off = hapticIntensity_ == PSR_INTENSITY_OFF;
		consoleRumble_[0] = off ? 0.0f : static_cast<float>(left) / 255.0f;
		consoleRumble_[1] = off ? 0.0f : static_cast<float>(right) / 255.0f;
		NotifyRumble();
		if(off)
			return;
		int percent;
		{
			std::lock_guard lock(mutex_);
			percent = tuning_.rumblePercent;
		}
		// The console's own intensity setting is applied by a DualSense itself;
		// other controllers get it here.
		float consoleScale = 1.0f;
		if(hapticIntensity_ == PSR_INTENSITY_MEDIUM)
			consoleScale = 0.5f;
		else if(hapticIntensity_ == PSR_INTENSITY_WEAK)
			consoleScale = 0.33f;
		for(Pad *pad : pads_)
		{
			const float scale = static_cast<float>(percent) / 100.0f * ((pad->dualsense || pad->edge) ? 1.0f : consoleScale);
			const auto l = static_cast<uint16_t>(std::clamp(left * 257.0f * scale, 0.0f, 65535.0f));
			const auto r = static_cast<uint16_t>(std::clamp(right * 257.0f * scale, 0.0f, 65535.0f));
			ApplyRumble(*pad, l, r);
		}
	});
}

void InputHub::TriggerEffects(uint8_t typeLeft, const uint8_t *left, uint8_t typeRight, const uint8_t *right)
{
	std::array<uint8_t, 10> leftData{}, rightData{};
	std::memcpy(leftData.data(), left, 10);
	std::memcpy(rightData.data(), right, 10);
	Post([this, typeLeft, typeRight, leftData, rightData] {
		bool enabled;
		{
			std::lock_guard lock(mutex_);
			enabled = tuning_.triggerEffects;
		}
		if(!enabled || triggerIntensity_ == PSR_INTENSITY_OFF)
			return;
		for(Pad *pad : pads_)
		{
			if(pad->dualsense || pad->edge)
				SendTriggerEffects(*pad, typeLeft, leftData.data(), typeRight, rightData.data());
		}
	});
}

void InputHub::SetLed(uint8_t red, uint8_t green, uint8_t blue)
{
	Post([this, red, green, blue] {
		bool enabled;
		{
			std::lock_guard lock(mutex_);
			enabled = tuning_.lightbar;
		}
		if(!enabled)
			return;
		for(Pad *pad : pads_)
		{
			if(pad->hasLed)
				SDL_SetGamepadLED(pad->gamepad, red, green, blue);
		}
	});
}

void InputHub::SetPlayerIndex(int index)
{
	Post([this, index] {
		for(Pad *pad : pads_)
			SDL_SetGamepadPlayerIndex(pad->gamepad, index);
	});
}

void InputHub::SetHapticIntensity(int intensity)
{
	Post([this, intensity] { hapticIntensity_ = intensity; });
}

void InputHub::SetTriggerIntensity(int intensity)
{
	Post([this, intensity] { triggerIntensity_ = intensity; });
}

void InputHub::ResetMotion()
{
	Post([this] {
		for(Pad *pad : pads_)
		{
			if(pad->motion)
				psr_motion_reset(pad->motion);
		}
		// (the pretend controller the mouse turns faces forward again too)
		mouseGyro_.Reset();
		mouseMotion_ = {};
		mouseGyroBusy_ = false;
		dirty_ = true;
	});
}

void InputHub::SetMicLed(bool muted)
{
	Post([this, muted] {
		for(Pad *pad : pads_)
		{
			if(!pad->dualsense && !pad->edge)
				continue;
			DualSenseEffects state{};
			state.enableBits2 |= 0x01 /* mic light */ | 0x02 /* mic */;
			state.micLightMode = muted ? 0x01 : 0x00;
			state.audioMuteBits = muted ? 0x08 : 0x00;
			SDL_SendGamepadEffect(pad->gamepad, &state, sizeof(state));
		}
	});
}

void InputHub::StopFeedback()
{
	Post([this] {
		const uint8_t clear[10] = {};
		for(Pad *pad : pads_)
		{
			if(pad->dualsense || pad->edge)
			{
				SendTriggerEffects(*pad, 0x05, clear, 0x05, clear);
				SendDualSenseRumble(*pad, 0, 0);
			}
			else if(pad->hasRumble)
				SDL_RumbleGamepad(pad->gamepad, 0, 0, 0);
		}
		hapticRumbleOn_ = false;
		consoleRumble_[0] = consoleRumble_[1] = 0.0f;
		hapticLevel_ = 0.0f;
		NotifyRumble();
		std::lock_guard lock(mutex_);
		hapticStrengths_.clear();
	});
}

void InputHub::PushHaptics(const uint8_t *pcm, size_t size)
{
	// Interleaved stereo signed 16-bit samples, one 10 ms packet at a time.
	const size_t sampleSize = 2 * sizeof(int16_t);
	if(!pcm || size < sampleSize || size % sampleSize != 0)
		return;

	std::string mode;
	int intensity;
	{
		std::lock_guard lock(mutex_);
		mode = tuning_.hapticsMode;
		intensity = tuning_.hapticsIntensity;
	}
	if(mode == "off" || intensity <= 0)
		return;

	const size_t count = size / sampleSize;
	uint32_t sumLeft = 0, sumRight = 0;
	for(size_t i = 0; i < count; i++)
	{
		int16_t left, right;
		std::memcpy(&left, pcm + i * sampleSize, sizeof(int16_t));
		std::memcpy(&right, pcm + i * sampleSize + sizeof(int16_t), sizeof(int16_t));
		sumLeft += static_cast<uint32_t>(std::abs(static_cast<int>(left))) * 2;
		sumRight += static_cast<uint32_t>(std::abs(static_cast<int>(right))) * 2;
	}
	uint32_t left = sumLeft / static_cast<uint32_t>(count);
	uint32_t right = sumRight / static_cast<uint32_t>(count);
	if(left <= kHapticRumbleMinStrength)
		left = 0;
	if(right <= kHapticRumbleMinStrength)
		right = 0;
	if(left == 0 && right == 0)
		return;
	left = std::min<uint32_t>(left * static_cast<uint32_t>(intensity) / 100, 65535);
	right = std::min<uint32_t>(right * static_cast<uint32_t>(intensity) / 100, 65535);
	// Some controllers ignore very small values: keep a perceptible minimum.
	if(left > 0 && left < (1u << 9))
		left = 1u << 9;
	if(right > 0 && right < (1u << 9))
		right = 1u << 9;

	std::lock_guard lock(mutex_);
	hapticStrengths_.push_back(static_cast<uint16_t>(std::max(left, right)));
	while(hapticStrengths_.size() > 20)
		hapticStrengths_.pop_front();
}

void InputHub::TickHaptics()
{
	const int64_t now = NowMs();
	if(now - lastHapticTickMs_ < kHapticPacketsPerRumble * 10)
		return;
	lastHapticTickMs_ = now;

	uint32_t strength = 0;
	{
		std::lock_guard lock(mutex_);
		for(int i = 0; i < kHapticPacketsPerRumble; i++)
		{
			if(!hapticStrengths_.empty())
			{
				strength += hapticStrengths_.front();
				hapticStrengths_.pop_front();
			}
		}
	}
	strength /= kHapticPacketsPerRumble;
	if(strength > 0 || hapticRumbleOn_)
	{
		for(Pad *pad : pads_)
			ApplyRumble(*pad, static_cast<uint16_t>(strength), static_cast<uint16_t>(strength));
		hapticLevel_ = static_cast<float>(strength) / 65535.0f;
		NotifyRumble();
	}
	hapticRumbleOn_ = strength > 0;
}

// ---------------------------------------------------------- keyboard and mouse

RawEvents InputHub::ParseRawInput(HRAWINPUT input)
{
	RawEvents events;
	RAWINPUT raw{};
	UINT size = sizeof(raw);
	if(GetRawInputData(input, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
		return events;

	if(raw.header.dwType == RIM_TYPEKEYBOARD)
	{
		const RAWKEYBOARD &keyboard = raw.data.keyboard;
		// 0xFF is a fake key some keyboards send as part of an escape sequence.
		if(keyboard.VKey == 0xFF || keyboard.MakeCode == 0)
			return events;
		RawEvent &event = events.items[events.count++];
		event.kind = RawEvent::Kind::Key;
		event.down = (keyboard.Flags & RI_KEY_BREAK) == 0;
		event.scanCode = static_cast<uint16_t>(keyboard.MakeCode | ((keyboard.Flags & RI_KEY_E0) ? 0xE000 : 0));
		event.virtualKey = keyboard.VKey;
	}
	else if(raw.header.dwType == RIM_TYPEMOUSE)
	{
		// One packet can say several things at once (two buttons released together,
		// a click during a movement): each is reported, the movement first.
		const RAWMOUSE &mouse = raw.data.mouse;
		const USHORT flags = mouse.usButtonFlags;
		if((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 && (mouse.lLastX != 0 || mouse.lLastY != 0))
		{
			RawEvent &event = events.items[events.count++];
			event.kind = RawEvent::Kind::MouseMove;
			event.dx = mouse.lLastX;
			event.dy = mouse.lLastY;
		}
		static const struct
		{
			USHORT down, up;
			int button;
		} kButtons[] = { { RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP, 0 },
			{ RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP, 1 },
			{ RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP, 2 } };
		for(const auto &entry : kButtons)
		{
			if((flags & (entry.down | entry.up)) == 0)
				continue;
			RawEvent &event = events.items[events.count++];
			event.kind = RawEvent::Kind::MouseButton;
			event.button = entry.button;
			// (both in one packet: a click shorter than the report, taken as released)
			event.down = (flags & entry.down) != 0 && (flags & entry.up) == 0;
		}
	}
	return events;
}

/// What the keyboard and the mouse buttons send, from what is held right now.
void InputHub::RecomputeKeyStateLocked()
{
	uint32_t buttons = 0;
	bool axis[8] = {};
	bool l2 = false, r2 = false;
	const KeyBind *first = tuning_.keys.empty() ? std::begin(kKeyBindings) : tuning_.keys.data();
	const KeyBind *last = tuning_.keys.empty() ? std::end(kKeyBindings) : tuning_.keys.data() + tuning_.keys.size();
	for(const uint16_t scan : heldKeys_)
	{
		for(const KeyBind *entry = first; entry != last; ++entry)
		{
			if(entry->scan != scan)
				continue;
			switch(entry->kind)
			{
				case BindKind::Button:
					buttons |= entry->value;
					break;
				case BindKind::Axis:
					if(entry->value < std::size(axis))
						axis[entry->value] = true;
					break;
				case BindKind::L2:
					l2 = true;
					break;
				case BindKind::R2:
					r2 = true;
					break;
			}
		}
	}
	if(tuning_.mouseMode == "rightStick" || tuning_.mouseMode == "gyro")
	{
		// Shooter convention: left button fires, right button aims.
		r2 = r2 || mouseDown_[0];
		l2 = l2 || mouseDown_[1];
		if(mouseDown_[2])
			buttons |= PSR_BUTTON_R3;
	}
	keyButtons_ = buttons;
	std::copy(std::begin(axis), std::end(axis), std::begin(keyAxis_));
	keyL2_ = l2;
	keyR2_ = r2;
}

bool InputHub::KeyBound(uint16_t scanCode)
{
	std::lock_guard lock(mutex_);
	const KeyBind *first = tuning_.keys.empty() ? std::begin(kKeyBindings) : tuning_.keys.data();
	const KeyBind *last = tuning_.keys.empty() ? std::end(kKeyBindings) : tuning_.keys.data() + tuning_.keys.size();
	return std::any_of(first, last, [scanCode](const KeyBind &key) { return key.scan == scanCode; });
}

void InputHub::KeyboardKey(uint16_t scanCode, bool down)
{
	{
		std::lock_guard lock(mutex_);
		if(!keyboardMouseEnabled_ || !tuning_.keyboard)
			return;
		// What is sent comes from the keys held: two keys given the same button keep
		// it pressed until both are up, and a key that repeats changes nothing.
		const auto held = std::find(heldKeys_.begin(), heldKeys_.end(), scanCode);
		if(down && held == heldKeys_.end())
			heldKeys_.push_back(scanCode);
		else if(!down && held != heldKeys_.end())
			heldKeys_.erase(held);
		else
			return;
		RecomputeKeyStateLocked();
		// A key of the game was pressed: the player is on the keyboard.
		const KeyBind *first = tuning_.keys.empty() ? std::begin(kKeyBindings) : tuning_.keys.data();
		const KeyBind *last = tuning_.keys.empty() ? std::end(kKeyBindings) : tuning_.keys.data() + tuning_.keys.size();
		if(down && std::any_of(first, last, [scanCode](const KeyBind &key) { return key.scan == scanCode; }))
			lastKbmInputMs_.store(NowMs(), std::memory_order_relaxed);
	}
	Post([this] { dirty_ = true; });
}

void InputHub::MouseMove(int dx, int dy)
{
	std::lock_guard lock(mutex_);
	if(!keyboardMouseEnabled_ || (tuning_.mouseMode != "rightStick" && tuning_.mouseMode != "gyro"))
		return;
	mouseAccumX_ += dx;
	mouseAccumY_ += dy;
	lastKbmInputMs_.store(NowMs(), std::memory_order_relaxed);
}

void InputHub::MousePosition(float x, float y)
{
	bool touching;
	{
		std::lock_guard lock(mutex_);
		mouseX_ = std::clamp(x, 0.0f, 1.0f);
		mouseY_ = std::clamp(y, 0.0f, 1.0f);
		touching = mouseTouching_;
	}
	if(touching)
		Post([this] { dirty_ = true; });
}

void InputHub::MouseButton(int button, bool down)
{
	{
		std::lock_guard lock(mutex_);
		if(!keyboardMouseEnabled_)
			return;
		if(button < 0 || button > 2)
			return;
		if(tuning_.mouseMode == "rightStick" || tuning_.mouseMode == "gyro")
		{
			mouseDown_[button] = down;
			RecomputeKeyStateLocked();
		}
		else if(tuning_.mouseMode == "touchpad")
		{
			if(button == 0)
				mouseTouching_ = down;
			else if(button == 1)
				mouseTouchClick_ = down;
		}
		else
			return;
		if(down)
			lastKbmInputMs_.store(NowMs(), std::memory_order_relaxed);
	}
	Post([this] { dirty_ = true; });
}

void InputHub::ReleaseKeyboardAndMouse()
{
	{
		std::lock_guard lock(mutex_);
		heldKeys_.clear();
		std::fill(std::begin(mouseDown_), std::end(mouseDown_), false);
		RecomputeKeyStateLocked();
		mouseAccumX_ = mouseAccumY_ = 0;
		mouseStickX_ = mouseStickY_ = 0;
		mouseTouching_ = false;
		mouseTouchClick_ = false;
	}
	Post([this] { dirty_ = true; });
}

void InputHub::TapButton(uint32_t button, int milliseconds)
{
	{
		std::lock_guard lock(mutex_);
		taps_.push_back(Tap{ button, NowMs() + milliseconds });
	}
	Post([this] { dirty_ = true; });
}

void InputHub::HoldButton(uint32_t button, bool down)
{
	{
		std::lock_guard lock(mutex_);
		if(down)
			heldButtons_ |= button;
		else
			heldButtons_ &= ~button;
	}
	Post([this] { dirty_ = true; });
}

void InputHub::TickTaps()
{
	const int64_t now = NowMs();
	std::lock_guard lock(mutex_);
	const size_t before = taps_.size();
	taps_.erase(std::remove_if(taps_.begin(), taps_.end(), [now](const Tap &tap) { return tap.untilMs <= now; }), taps_.end());
	if(taps_.size() != before)
		dirty_ = true;
	if(!taps_.empty())
		dirty_ = true; // keep ticking until they expire
}

void InputHub::RumbleTest(int id)
{
	Post([this, id] {
		if(Pad *pad = FindPad(static_cast<uint32_t>(id)))
		{
			ApplyRumble(*pad, 0xB000, 0xB000);
			pad->rumbleTestUntilMs = NowMs() + 450;
		}
	});
}

// ------------------------------------------------------------------ SDL thread

InputHub::Pad *InputHub::FindPad(uint32_t joystickId)
{
	for(Pad *pad : pads_)
	{
		if(pad->id == joystickId)
			return pad;
	}
	return nullptr;
}

void InputHub::AddPad(uint32_t joystickId)
{
	if(FindPad(joystickId))
		return;
	SDL_Gamepad *gamepad = SDL_OpenGamepad(joystickId);
	if(!gamepad)
	{
		LogWarn("input", "Cannot open controller {}: {}", joystickId, SDL_GetError());
		return;
	}
	Pad *pad = new Pad();
	pad->id = joystickId;
	pad->gamepad = gamepad;
	const char *name = SDL_GetGamepadName(gamepad);
	pad->name = name ? name : "Controller";

	const SDL_GamepadType type = SDL_GetGamepadType(gamepad);
	const Uint16 vendor = SDL_GetGamepadVendor(gamepad);
	const Uint16 product = SDL_GetGamepadProduct(gamepad);
	pad->edge = vendor == 0x054C && product == 0x0DF2;
	pad->dualsense = type == SDL_GAMEPAD_TYPE_PS5 && !pad->edge;
	pad->dualshock4 = type == SDL_GAMEPAD_TYPE_PS4;
	pad->firmware = SDL_GetGamepadFirmwareVersion(gamepad);
	pad->nintendoLabels = SDL_GetGamepadButtonLabel(gamepad, SDL_GAMEPAD_BUTTON_SOUTH) == SDL_GAMEPAD_BUTTON_LABEL_B;

	const SDL_PropertiesID properties = SDL_GetGamepadProperties(gamepad);
	pad->hasRumble = SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
	pad->hasLed = SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
	pad->hasTouchpad = SDL_GetNumGamepadTouchpads(gamepad) > 0;
	pad->hasMotion = SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO);
	if(motionEnabled_)
		ConfigureMotion(*pad);
	pads_.push_back(pad);
	LogInfo("input", "Controller connected: {} (rumble {}, touchpad {}, motion {}, light {})", pad->name, pad->hasRumble, pad->hasTouchpad,
			pad->hasMotion, pad->hasLed);
	dirty_ = true;
}

void InputHub::RemovePad(uint32_t joystickId)
{
	for(auto it = pads_.begin(); it != pads_.end(); ++it)
	{
		Pad *pad = *it;
		if(pad->id != joystickId)
			continue;
		LogInfo("input", "Controller disconnected: {}", pad->name);
		if(pad->motion)
			psr_motion_destroy(pad->motion);
		SDL_CloseGamepad(pad->gamepad);
		delete pad;
		pads_.erase(it);
		dirty_ = true;
		return;
	}
}

void InputHub::ConfigureMotion(Pad &pad)
{
	if(!pad.hasMotion)
		return;
	SDL_SetGamepadSensorEnabled(pad.gamepad, SDL_SENSOR_ACCEL, motionEnabled_);
	SDL_SetGamepadSensorEnabled(pad.gamepad, SDL_SENSOR_GYRO, motionEnabled_);
	// A fresh tracker starts from the first sample after the sensors wake up.
	if(pad.motion)
		psr_motion_destroy(pad.motion);
	pad.motion = motionEnabled_ ? psr_motion_create() : nullptr;
}

void InputHub::RefreshInfoLocked()
{
	infos_.clear();
	for(Pad *pad : pads_)
	{
		ControllerInfo info;
		info.id = static_cast<int>(pad->id);
		info.name = pad->name;
		const SDL_GamepadType type = SDL_GetGamepadType(pad->gamepad);
		if(pad->edge)
			info.kind = "dualsense_edge";
		else if(pad->dualsense)
			info.kind = "dualsense";
		else if(pad->dualshock4)
			info.kind = "dualshock4";
		else if(type == SDL_GAMEPAD_TYPE_XBOX360 || type == SDL_GAMEPAD_TYPE_XBOXONE)
			info.kind = "xbox";
		else if(type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR
				|| type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT)
			info.kind = "switch";
		else
			info.kind = "generic";

		switch(SDL_GetGamepadConnectionState(pad->gamepad))
		{
			case SDL_JOYSTICK_CONNECTION_WIRED:
				info.connection = "usb";
				break;
			case SDL_JOYSTICK_CONNECTION_WIRELESS:
				info.connection = "bluetooth";
				break;
			default:
				info.connection = "unknown";
				break;
		}
		int percent = -1;
		const SDL_PowerState power = SDL_GetGamepadPowerInfo(pad->gamepad, &percent);
		info.batteryPct = (power == SDL_POWERSTATE_NO_BATTERY || power == SDL_POWERSTATE_UNKNOWN) ? -1 : percent;
		info.charging = power == SDL_POWERSTATE_CHARGING || power == SDL_POWERSTATE_CHARGED;
		info.rumble = pad->hasRumble || pad->dualsense || pad->edge;
		info.triggerEffects = pad->dualsense || pad->edge;
		info.touchpad = pad->hasTouchpad;
		info.motion = pad->hasMotion;
		info.led = pad->hasLed;
		infos_.push_back(std::move(info));
	}
}

/// What the buttons held on a controller send, once remapped: PSR_BUTTON_*
/// bits, plus kPadL2 / kPadR2 for a button that acts as a trigger.
uint32_t InputHub::MappedButtons(const Pad &pad) const
{
	// A Nintendo layout read by its printed labels: A (on the right) is where Circle
	// is, so the two pairs of face buttons change places. Done on what is pressed,
	// not on what is sent: a button the user gave another role sends exactly that.
	const bool byLabel = pad.nintendoLabels && !live_.buttonsByPosition;
	uint32_t bits = 0;
	for(uint32_t held = pad.physical & ~pad.withheld, button = 0; held != 0; held >>= 1, button++)
	{
		if(held & 1u)
			bits |= live_.remap[byLabel && button < 4 ? (button ^ 1u) : button];
	}
	return bits;
}

/// MappedButtons, plus the button an analog trigger sends when it was given a
/// button's role (pressed past half way): what the combinations of buttons look at.
uint32_t InputHub::EffectiveButtons(const Pad &pad) const
{
	uint32_t bits = MappedButtons(pad);
	if(live_.remapL2 != kPadL2 && live_.remapL2 != kPadR2 && ShapeTrigger(pad.l2, live_.triggerDeadzone) > 127)
		bits |= live_.remapL2;
	if(live_.remapR2 != kPadL2 && live_.remapR2 != kPadR2 && ShapeTrigger(pad.r2, live_.triggerDeadzone) > 127)
		bits |= live_.remapR2;
	return bits;
}

/// The quick menu's combination, the moment it becomes complete. Looked at after
/// every button and on every turn: a trigger given a button's role completes it
/// too. Not while the controllers are not driving the stream (window in the
/// background): buttons that reach no game open no menu either.
void InputHub::TickMenuChord()
{
	bool enabled;
	{
		std::lock_guard lock(mutex_);
		enabled = controllersEnabled_ || navEnabled_; // (it closes the menu it opened)
	}
	const uint32_t chord = live_.menuChord;
	bool held = false;
	if(enabled && chord != 0)
	{
		uint32_t buttons = 0;
		for(const Pad *pad : pads_)
			buttons |= EffectiveButtons(*pad);
		held = (buttons & chord) == chord;
	}
	if(held && !menuChordHeld_)
	{
		std::function<void()> callback;
		{
			std::lock_guard lock(mutex_);
			callback = menuChord_;
		}
		if(callback)
			callback();
	}
	menuChordHeld_ = held;
}

namespace {

/// What a controller asks of the interface, and the name it is told by.
enum NavBit : uint32_t
{
	kNavUp = 1u << 0,
	kNavDown = 1u << 1,
	kNavLeft = 1u << 2,
	kNavRight = 1u << 3,
	kNavAccept = 1u << 4,
	kNavBack = 1u << 5,
	kNavExtra = 1u << 6,
	kNavMore = 1u << 7,
	kNavPrevious = 1u << 8,
	kNavNext = 1u << 9,
	kNavPageUp = 1u << 10,
	kNavPageDown = 1u << 11,
	kNavMenu = 1u << 12,
};
constexpr const char *kNavNames[] = { "up", "down", "left", "right", "accept", "back", "extra", "more", "previous", "next", "pageUp", "pageDown", "menu" };
constexpr uint32_t kNavDirections = kNavUp | kNavDown | kNavLeft | kNavRight;
/// Held, these are pressed again and again: slowly at first, then faster.
constexpr uint32_t kNavRepeating = kNavDirections | kNavPageUp | kNavPageDown;
constexpr int64_t kNavFirstAgainMs = 360;
constexpr int64_t kNavAgainMs = 105;
constexpr int64_t kNavFastMs = 60;
constexpr int kNavFastAfter = 7;
constexpr int64_t kNavBackHeldMs = 800;
/// A stick counts as a direction from the first share of its travel on, until it is back under the second.
constexpr float kNavStickOn = 0.58f;
constexpr float kNavStickOff = 0.40f;

} // namespace

/// The game takes the controllers back: what is still held was pressed for the interface, and
/// stays out of the game until it is released.
void InputHub::WithholdHeld()
{
	navOn_ = false;
	for(Pad *pad : pads_)
	{
		pad->withheld = pad->physical;
		// (pulled for good, that is: a finger rests on a trigger, or it does not quite come back)
		pad->withheldL2 = pad->l2 > kTriggerPulled;
		pad->withheldR2 = pad->r2 > kTriggerPulled;
	}
}

/// The controllers in the interface: each thing they ask of it, once when the button is
/// pressed, then again while it is held for those that repeat.
void InputHub::TickNav(int64_t now)
{
	NavSink sink;
	{
		std::lock_guard lock(mutex_);
		if(navEnabled_)
			sink = navSink_;
	}
	uint32_t held = 0;
	float scroll = 0.0f;
	for(const Pad *pad : pads_)
	{
		const auto down = [pad](SDL_GamepadButton button) { return (pad->physical >> button) & 1u; };
		// (by its labels on a Nintendo controller, where A is on the right, as in the game)
		const bool byLabel = pad->nintendoLabels && !live_.buttonsByPosition;
		held |= down(SDL_GAMEPAD_BUTTON_DPAD_UP) ? kNavUp : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? kNavDown : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? kNavLeft : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? kNavRight : 0u;
		held |= down(byLabel ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH) ? kNavAccept : 0u;
		held |= down(byLabel ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST) ? kNavBack : 0u;
		held |= down(byLabel ? SDL_GAMEPAD_BUTTON_NORTH : SDL_GAMEPAD_BUTTON_WEST) ? kNavExtra : 0u;
		held |= down(byLabel ? SDL_GAMEPAD_BUTTON_WEST : SDL_GAMEPAD_BUTTON_NORTH) ? kNavMore : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ? kNavPrevious : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) ? kNavNext : 0u;
		held |= pad->l2 > kTriggerPulled ? kNavPageUp : 0u;
		held |= pad->r2 > kTriggerPulled ? kNavPageDown : 0u;
		held |= down(SDL_GAMEPAD_BUTTON_START) ? kNavMenu : 0u;
		// The left stick: the direction it is pushed in most.
		const float x = static_cast<float>(pad->axis[0]) / 32767.0f, y = static_cast<float>(pad->axis[1]) / 32767.0f;
		const auto pushed = [this](float amount, uint32_t bit) { return amount > ((navHeld_ & bit) != 0 ? kNavStickOff : kNavStickOn); };
		if(std::fabs(x) > std::fabs(y))
			held |= pushed(-x, kNavLeft) ? kNavLeft : pushed(x, kNavRight) ? kNavRight : 0u;
		else
			held |= pushed(-y, kNavUp) ? kNavUp : pushed(y, kNavDown) ? kNavDown : 0u;
		const float turn = static_cast<float>(pad->axis[3]) / 32767.0f;
		if(std::fabs(turn) > std::fabs(scroll))
			scroll = turn;
	}
	if(held != 0 || std::fabs(scroll) > 0.2f)
		navUsedMs_ = now;
	if(!sink)
	{
		if(navOn_)
		{
			WithholdHeld();
			dirty_ = true;
		}
		navHeld_ = held;
		return;
	}
	if(!navOn_)
	{
		// (what is held when it begins was pressed for the game, or for another program)
		navOn_ = true;
		navHeld_ = held;
		navRepeats_ = 0;
		navUsedMs_ = now;
	}
	const uint32_t pressed = held & ~navHeld_;
	navHeld_ = held;
	for(size_t i = 0; i < std::size(kNavNames); i++)
	{
		if((pressed >> i) & 1u)
			sink(kNavNames[i], false, 0.0f);
	}
	if(const uint32_t first = pressed & (kNavRepeating | kNavBack); first != 0)
	{
		navRepeats_ = first & (~first + 1u); // (one at a time)
		navTimes_ = 0;
		navNextMs_ = now + (navRepeats_ == kNavBack ? kNavBackHeldMs : kNavFirstAgainMs);
	}
	else if(navRepeats_ != 0 && (held & navRepeats_) == 0)
		navRepeats_ = 0;
	else if(navRepeats_ != 0 && now >= navNextMs_)
	{
		navTimes_++;
		for(size_t i = 0; i < std::size(kNavNames); i++)
		{
			if((navRepeats_ >> i) & 1u)
				sink(kNavNames[i], true, 0.0f);
		}
		if(navRepeats_ == kNavBack)
			navRepeats_ = 0;
		else
			navNextMs_ = std::max(now, navNextMs_) + (navTimes_ >= kNavFastAfter ? kNavFastMs : kNavAgainMs);
	}
	// The right stick scrolls, the further it is pushed the faster.
	if(std::fabs(scroll) > 0.2f && now - navScrollMs_ >= 8)
	{
		navScrollMs_ = now;
		const float amount = (std::fabs(scroll) - 0.2f) / 0.8f;
		sink("scroll", false, std::copysign(std::min(1.0f, amount * amount * 0.7f + amount * 0.3f), scroll));
	}
}

/// The combination that switches the D-pad between its normal role and swipes
/// on the touchpad. It must be held for a moment, alone: pressing it on the
/// way to a larger combination (the quick menu's) does not count.
void InputHub::TickDpadChord(int64_t now)
{
	bool enabled;
	{
		std::lock_guard lock(mutex_);
		enabled = controllersEnabled_;
	}
	if(!live_.dpadTouch || live_.dpadTouchChord == 0 || !haveSink_ || !enabled)
	{
		dpadChordSinceMs_ = 0;
		dpadChordFired_ = false;
		return;
	}
	uint32_t held = 0;
	for(const Pad *pad : pads_)
		held |= EffectiveButtons(*pad);
	if((held & kChordButtons) != live_.dpadTouchChord)
	{
		dpadChordSinceMs_ = 0;
		dpadChordFired_ = false;
		return;
	}
	if(dpadChordSinceMs_ == 0)
		dpadChordSinceMs_ = now;
	else if(!dpadChordFired_ && now - dpadChordSinceMs_ >= kDpadChordHoldMs)
	{
		dpadChordFired_ = true;
		dpadSwipeMode_ = !dpadSwipeMode_;
		dirty_ = true;
		std::function<void(bool)> callback;
		{
			std::lock_guard lock(mutex_);
			callback = dpadTouchChanged_;
		}
		if(callback)
			callback(dpadSwipeMode_);
	}
}

void InputHub::Publish()
{
	dirty_ = false;
	const InputTuning &tuning = live_;
	StateSink sink;
	bool controllersEnabled, keyboardMouseEnabled, ps5;
	uint32_t keyButtons, heldButtons, tapButtons = 0;
	bool keyAxis[8];
	bool keyL2, keyR2, mouseTouching, mouseTouchClick;
	float mouseX, mouseY, mouseStickX, mouseStickY;
	const int64_t publishUs = static_cast<int64_t>(SDL_GetTicksNS() / 1000);
	bool gyroMode = false, gyroDue = false;
	double gyroDx = 0, gyroDy = 0;
	{
		std::lock_guard lock(mutex_);
		sink = sink_;
		controllersEnabled = controllersEnabled_;
		keyboardMouseEnabled = keyboardMouseEnabled_;
		// The mouse as the controller's motion sensor: what it moved is taken every
		// two milliseconds at most (this runs at every controller report: the state
		// sent must not change four thousand times a second).
		gyroMode = keyboardMouseEnabled && tuning.mouseMode == "gyro";
		if(gyroMode && (mouseGyroUs_ == 0 || publishUs - mouseGyroUs_ >= 2000))
		{
			gyroDue = true;
			gyroDx = mouseAccumX_;
			gyroDy = mouseAccumY_;
			mouseAccumX_ = 0;
			mouseAccumY_ = 0;
		}
		ps5 = ps5_;
		keyButtons = keyButtons_;
		heldButtons = heldButtons_;
		for(const Tap &tap : taps_)
			tapButtons |= tap.button;
		std::memcpy(keyAxis, keyAxis_, sizeof(keyAxis));
		keyL2 = keyL2_;
		keyR2 = keyR2_;
		mouseTouching = mouseTouching_;
		mouseTouchClick = mouseTouchClick_;
		mouseX = mouseX_;
		mouseY = mouseY_;

		// Mouse movement becomes a stick deflection that falls back to the centre.
		if(!keyboardMouseEnabled || tuning.mouseMode != "rightStick")
		{
			mouseStickX_ = mouseStickY_ = 0;
			mouseStickUs_ = 0;
		}
		else if(mouseAccumX_ == 0 && mouseAccumY_ == 0 && mouseStickX_ == 0 && mouseStickY_ == 0)
			mouseStickUs_ = 0; // at rest: the next movement starts a new measure
		else if(const int64_t nowUs = static_cast<int64_t>(SDL_GetTicksNS() / 1000);
				mouseStickUs_ == 0 || nowUs - mouseStickUs_ >= 250)
		{
			// The deflection follows the speed of the mouse (counts per 4 ms, the pace
			// this was tuned at), smoothed over a few milliseconds. Both come from the
			// time really elapsed: this runs at every controller report and after every
			// key, and the aim must not depend on how often.
			const float elapsedMs
					= mouseStickUs_ == 0 ? 4.0f : std::min(static_cast<float>(nowUs - mouseStickUs_) / 1000.0f, 16.0f);
			mouseStickUs_ = nowUs;
			const float gain = static_cast<float>(tuning.mouseSensitivity) / 100.0f / 28.0f * (4.0f / elapsedMs);
			// (wider than the stick's range: a mouse that reports less often than this
			// runs delivers its movement in bursts, which the smoothing spreads out)
			const float targetX = std::clamp(static_cast<float>(mouseAccumX_) * gain, -8.0f, 8.0f);
			const float targetY = std::clamp(static_cast<float>(mouseAccumY_) * gain, -8.0f, 8.0f);
			mouseAccumX_ = 0;
			mouseAccumY_ = 0;
			const float follow = 1.0f - std::exp(-elapsedMs / 5.0f); // 0.55 for 4 ms
			mouseStickX_ += (targetX - mouseStickX_) * follow;
			mouseStickY_ += (targetY - mouseStickY_) * follow;
			if(std::fabs(mouseStickX_) < 0.01f)
				mouseStickX_ = 0;
			if(std::fabs(mouseStickY_) < 0.01f)
				mouseStickY_ = 0;
		}
		mouseStickX = std::clamp(mouseStickX_, -1.0f, 1.0f);
		mouseStickY = std::clamp(mouseStickY_, -1.0f, 1.0f);
	}
	if(!sink)
		return;
	// (this can come before the turn that sees the interface let go of them: see TickNav)
	if(controllersEnabled && navOn_)
		WithholdHeld();

	const float touchWidth = ps5 ? kPs5TouchpadWidth : kPs4TouchpadWidth;
	const float touchHeight = ps5 ? kPs5TouchpadHeight : kPs4TouchpadHeight;

	psr_controller_state out;
	psr_controller_state_idle(&out);
	float leftX = 0, leftY = 0, rightX = 0, rightY = 0;
	bool motionTaken = false;
	int touchSlot = 0;

	if(controllersEnabled)
	{
		for(Pad *pad : pads_)
		{
			uint32_t mapped = MappedButtons(*pad);
			// The analog triggers: to a trigger (possibly the other one), or to a
			// button pressed past half way.
			uint8_t l2 = 0, r2 = 0;
			const auto drive = [&](uint8_t raw, uint32_t target) {
				if(target == kPadL2)
					l2 = std::max(l2, raw);
				else if(target == kPadR2)
					r2 = std::max(r2, raw);
				else if(raw > 127)
					mapped |= target;
			};
			drive(pad->withheldL2 ? 0 : ShapeTrigger(pad->l2, tuning.triggerDeadzone), tuning.remapL2);
			drive(pad->withheldR2 ? 0 : ShapeTrigger(pad->r2, tuning.triggerDeadzone), tuning.remapR2);
			if(mapped & kPadL2)
				l2 = 255;
			if(mapped & kPadR2)
				r2 = 255;

			uint32_t buttons = mapped & 0xFFFFu;
			if(!tuning.touchpad)
				buttons &= ~static_cast<uint32_t>(PSR_BUTTON_TOUCHPAD);
			out.buttons |= buttons;
			out.l2 = std::max(out.l2, l2);
			out.r2 = std::max(out.r2, r2);

			float lx, ly, rx, ry;
			ShapeStick(pad->axis[0], pad->axis[1], tuning.deadzoneLeft, tuning.curve, lx, ly);
			ShapeStick(pad->axis[2], pad->axis[3], tuning.deadzoneRight, tuning.curve, rx, ry);
			if(lx * lx + ly * ly > leftX * leftX + leftY * leftY)
			{
				leftX = lx;
				leftY = ly;
			}
			if(rx * rx + ry * ry > rightX * rightX + rightY * rightY)
			{
				rightX = rx;
				rightY = ry;
			}

			if(tuning.touchpad)
			{
				for(const auto &finger : pad->fingers)
				{
					if(!finger.down || touchSlot >= 2)
						continue;
					out.touches[touchSlot].x = static_cast<uint16_t>(std::clamp(finger.x, 0.0f, 1.0f) * touchWidth);
					out.touches[touchSlot].y = static_cast<uint16_t>(std::clamp(finger.y, 0.0f, 1.0f) * touchHeight);
					out.touches[touchSlot].id = finger.id;
					touchSlot++;
				}
			}
			if(tuning.motion && pad->motion && !motionTaken)
			{
				psr_motion_apply(pad->motion, &out);
				motionTaken = true;
			}
		}
	}

	if(keyboardMouseEnabled)
	{
		out.buttons |= keyButtons;
		if(keyL2)
			out.l2 = 255;
		if(keyR2)
			out.r2 = 255;
		const float kx = (keyAxis[1] ? 1.0f : 0.0f) - (keyAxis[0] ? 1.0f : 0.0f);
		const float ky = (keyAxis[3] ? 1.0f : 0.0f) - (keyAxis[2] ? 1.0f : 0.0f);
		const float krx = (keyAxis[5] ? 1.0f : 0.0f) - (keyAxis[4] ? 1.0f : 0.0f);
		const float kry = (keyAxis[7] ? 1.0f : 0.0f) - (keyAxis[6] ? 1.0f : 0.0f);
		if(kx != 0 || ky != 0)
		{
			// Diagonals stay on the unit circle, like a real stick.
			const float length = std::sqrt(kx * kx + ky * ky);
			leftX = kx / length;
			leftY = ky / length;
		}
		if(krx != 0 || kry != 0)
		{
			const float length = std::sqrt(krx * krx + kry * kry);
			rightX = krx / length;
			rightY = kry / length;
		}
		if(mouseStickX != 0 || mouseStickY != 0)
		{
			rightX = mouseStickX;
			rightY = mouseStickY;
		}
		if(tuning.mouseMode == "touchpad")
		{
			if(mouseTouching && touchSlot < 2)
			{
				if(mouseTouchId_ < 0)
				{
					mouseTouchId_ = static_cast<int8_t>(touchIdNext_);
					touchIdNext_ = (touchIdNext_ + 1) & 0x7f;
				}
				out.touches[touchSlot].x = static_cast<uint16_t>(mouseX * touchWidth);
				out.touches[touchSlot].y = static_cast<uint16_t>(mouseY * touchHeight);
				out.touches[touchSlot].id = mouseTouchId_;
				touchSlot++;
			}
			else
				mouseTouchId_ = -1;
			if(mouseTouchClick)
				out.buttons |= PSR_BUTTON_TOUCHPAD;
		}
	}

	// The D-pad as a finger on the touchpad: holding a direction puts the finger
	// down in the middle and slides it that way; letting go lifts it.
	const int64_t nowMs = NowMs();
	const bool swipes = tuning.dpadTouch && (tuning.dpadTouchChord == 0 || dpadSwipeMode_);
	const uint32_t directions = swipes ? (out.buttons & kDpadMask) : 0;
	if(directions != 0)
	{
		out.buttons &= ~kDpadMask;
		if(dpadTouchId_ < 0)
		{
			dpadTouchId_ = static_cast<int8_t>(touchIdNext_);
			touchIdNext_ = (touchIdNext_ + 1) & 0x7f;
			dpadTouchX_ = touchWidth / 2.0f;
			dpadTouchY_ = touchHeight / 2.0f;
			dpadTouchTickMs_ = nowMs;
		}
		else if(dpadTouchEndAtMs_ != 0)
		{
			// Pressed again before the finger was lifted: the time spent released is
			// not a movement.
			dpadTouchTickMs_ = nowMs;
		}
		else if(const int64_t steps = (nowMs - dpadTouchTickMs_) / 10; steps > 0)
		{
			dpadTouchTickMs_ += steps * 10;
			const float travel = static_cast<float>(std::min<int64_t>(steps, 10) * std::clamp(tuning.dpadTouchSpeed, 1, 200));
			if(directions & PSR_BUTTON_DPAD_LEFT)
				dpadTouchX_ -= travel;
			if(directions & PSR_BUTTON_DPAD_RIGHT)
				dpadTouchX_ += travel;
			if(directions & PSR_BUTTON_DPAD_UP)
				dpadTouchY_ -= travel;
			if(directions & PSR_BUTTON_DPAD_DOWN)
				dpadTouchY_ += travel;
			dpadTouchX_ = std::clamp(dpadTouchX_, 0.0f, touchWidth);
			dpadTouchY_ = std::clamp(dpadTouchY_, 0.0f, touchHeight);
		}
		dpadTouchEndAtMs_ = 0;
	}
	else if(dpadTouchId_ >= 0)
	{
		if(dpadTouchEndAtMs_ == 0)
			dpadTouchEndAtMs_ = nowMs + kDpadTouchReleaseMs;
		else if(nowMs >= dpadTouchEndAtMs_)
		{
			dpadTouchId_ = -1;
			dpadTouchEndAtMs_ = 0;
		}
	}
	if(dpadTouchId_ >= 0 && touchSlot < 2)
	{
		out.touches[touchSlot].x = static_cast<uint16_t>(dpadTouchX_);
		out.touches[touchSlot].y = static_cast<uint16_t>(dpadTouchY_);
		out.touches[touchSlot].id = dpadTouchId_;
		touchSlot++;
	}

	// The mouse as the motion of the controller (see MouseGyro). It replaces what a
	// real controller reports: one lying on the desk is not what the player aims with.
	if(gyroMode)
	{
		if(gyroDue)
		{
			// One picture of the game: 120, 60 or 30 a second ("mouse.gyroWindow" says 8, 17 or 33 ms).
			const double windowUs = tuning.mouseGyroWindowMs <= 10 ? 1.0e6 / 120.0 : tuning.mouseGyroWindowMs >= 25 ? 1.0e6 / 30.0 : 1.0e6 / 60.0;
			mouseGyroBusy_ = mouseGyro_.Update(gyroDx, gyroDy, publishUs, tuning.mouseSensitivity, windowUs, mouseMotion_);
			mouseGyroUs_ = publishUs;
		}
		mouseGyroOn_ = true;
		out.gyro_x = mouseMotion_.gyro[0];
		out.gyro_y = mouseMotion_.gyro[1];
		out.gyro_z = mouseMotion_.gyro[2];
		out.accel_x = mouseMotion_.accel[0];
		out.accel_y = mouseMotion_.accel[1];
		out.accel_z = mouseMotion_.accel[2];
		out.orient_x = mouseMotion_.orient[0];
		out.orient_y = mouseMotion_.orient[1];
		out.orient_z = mouseMotion_.orient[2];
		out.orient_w = mouseMotion_.orient[3];
	}
	else if(mouseGyroOn_)
	{
		// The game no longer has the mouse (or the mouse another role): whatever
		// was still to be told of its last movement is dropped with it.
		mouseGyroOn_ = false;
		mouseGyroBusy_ = false;
		mouseGyroUs_ = 0;
		mouseGyro_.Reset();
		mouseMotion_ = {};
	}

	// Buttons pressed from the interface always go through.
	out.buttons |= heldButtons | tapButtons;

	if(tuning.swapSticks)
	{
		std::swap(leftX, rightX);
		std::swap(leftY, rightY);
	}
	if(tuning.invertLeftY)
		leftY = -leftY;
	if(tuning.invertRightY)
		rightY = -rightY;
	out.left_x = ToAxis(leftX);
	out.left_y = ToAxis(leftY);
	out.right_x = ToAxis(rightX);
	out.right_y = ToAxis(rightY);
	out.touch_id_next = touchIdNext_;

	if(haveLastState_ && std::memcmp(&out, &lastState_, sizeof(out)) == 0)
		return;
	if((out.buttons & PSR_BUTTON_PS) != 0 && !(haveLastState_ && (lastState_.buttons & PSR_BUTTON_PS) != 0))
	{
		std::function<void()> pressed;
		{
			std::lock_guard lock(mutex_);
			pressed = homePressed_;
		}
		if(pressed)
			pressed();
	}
	lastState_ = out;
	haveLastState_ = true;
	sink(out);
}

void InputHub::EmitTestSnapshots()
{
	std::function<void(const json &)> sink;
	{
		std::lock_guard lock(mutex_);
		sink = testSink_;
	}
	if(!sink)
		return;
	const int64_t now = NowMs();
	if(now - lastTestEmitMs_ < 33)
		return;
	lastTestEmitMs_ = now;
	for(Pad *pad : pads_)
	{
		json touches = json::array();
		for(const auto &finger : pad->fingers)
		{
			if(finger.down)
				touches.push_back({ { "x", finger.x }, { "y", finger.y } });
		}
		// The test view shows the controller itself: buttons as they are, not as remapped.
		uint32_t buttons = 0;
		for(uint32_t held = pad->physical, button = 0; held != 0; held >>= 1, button++)
		{
			if(held & 1u)
				buttons |= ButtonBit(static_cast<Uint8>(button));
		}
		sink({ { "id", static_cast<int>(pad->id) },
				{ "buttons", buttons },
				{ "l2", pad->l2 },
				{ "r2", pad->r2 },
				{ "lx", pad->axis[0] / 32767.0 },
				{ "ly", pad->axis[1] / 32767.0 },
				{ "rx", pad->axis[2] / 32767.0 },
				{ "ry", pad->axis[3] / 32767.0 },
				{ "touches", std::move(touches) },
				{ "gyro", { pad->gyro[0], pad->gyro[1], pad->gyro[2] } },
				{ "accel", { pad->accel[0], pad->accel[1], pad->accel[2] } } });
	}
}

void InputHub::ThreadMain()
{
	SetThreadDescription(GetCurrentThread(), L"Distalink input");
	// What the player does must not wait behind ordinary work when the processor
	// is busy. This thread sleeps nearly all the time (one percent of a core
	// during a stream), so running ahead of the others takes nothing from them.
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

	SDL_SetHint(SDL_HINT_APP_NAME, "Distalink");
	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
	// There is no SDL window: controllers must report regardless of focus, and
	// device arrival is watched by SDL's own thread.
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
	// Full DualSense / DualShock 4 reports (rumble, motion, touchpad) over Bluetooth too.
	SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED, "1");
	// A small device buffer keeps the sound close to the picture.
	SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");

	if(!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_AUDIO))
	{
		LogError("input", "SDL could not start: {}", SDL_GetError());
		running_ = false;
		std::lock_guard lock(mutex_);
		over_ = true;
		tasks_.clear();
		return;
	}
	wakeEvent_ = SDL_RegisterEvents(1);
	wil::unique_handle streamWake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
	wil::unique_handle pollTimer(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
			TIMER_MODIFY_STATE | SYNCHRONIZE));
	InputWakeSignal wake{ GetCurrentThreadId(), streamWake.get() };
	const bool watching = streamWake && pollTimer && SDL_AddEventWatch(SignalInputThread, &wake);
	LogInfo("input", "SDL {}.{}.{} ready", SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
			SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
	ready_ = true;

	bool controllersChanged = true;
	while(running_)
	{
		const bool testingRumble = !haveSink_ && std::any_of(pads_.begin(), pads_.end(), [](const Pad *pad) { return pad->rumbleTestUntilMs != 0; });
		bool testing, pollPad;
		{
			std::unique_lock lock(mutex_);
			if(!haveSink_ && !testSink_ && !testingRumble && !controllersChanged)
			{
				// Without an SDL window, SDL_WaitEventTimeout internally pumps every
				// millisecond. At rest, only device changes and battery status need polling;
				// a controller in the interface is looked at often enough to feel immediate, and
				// less so once it has been left alone for a while.
				const bool moving = navEnabled_ && navSink_ && !pads_.empty();
				const int64_t quietMs = moving ? NowMs() - navUsedMs_ : 0;
				const auto rest = std::chrono::milliseconds(!moving ? 100 : quietMs < 4000 ? 4 : quietMs < 60000 ? 12 : 25);
				idleWake_.wait_for(lock, rest, [this, moving] { return !running_ || !tasks_.empty() || testSink_ || (navEnabled_ && navSink_ && !pads_.empty()) != moving; });
			}
			testing = static_cast<bool>(testSink_);
			pollPad = (controllersEnabled_ || navEnabled_) && !pads_.empty();
		}
		if(!running_)
			break;
		const bool needMotion = (haveSink_ && live_.motion) || testing;
		if(needMotion != motionEnabled_)
		{
			motionEnabled_ = needMotion;
			for(Pad *pad : pads_)
				ConfigureMotion(*pad);
		}
		SDL_Event event;
		bool got;
		if(haveSink_)
			got = WaitForStreamEvent(event, watching ? streamWake.get() : nullptr, pollTimer.get(), pollPad);
		else if(testing || testingRumble)
			got = SDL_WaitEventTimeout(&event, 4);
		else
			got = SDL_PollEvent(&event);
		while(got)
		{
			switch(event.type)
			{
				case SDL_EVENT_AUDIO_DEVICE_ADDED:
				case SDL_EVENT_AUDIO_DEVICE_REMOVED:
					if(!event.adevice.recording)
					{
						std::function<void()> callback;
						{
							std::lock_guard lock(mutex_);
							callback = audioOutputsChanged_;
						}
						if(callback)
							callback();
					}
					break;
				case SDL_EVENT_GAMEPAD_ADDED:
					AddPad(event.gdevice.which);
					controllersChanged = true;
					break;
				case SDL_EVENT_GAMEPAD_REMOVED:
					RemovePad(event.gdevice.which);
					controllersChanged = true;
					break;
				case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
				case SDL_EVENT_GAMEPAD_BUTTON_UP:
					if(Pad *pad = FindPad(event.gbutton.which))
					{
						const bool down = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
						if(event.gbutton.button == SDL_GAMEPAD_BUTTON_MISC1 && (pad->dualsense || pad->edge))
						{
							if(down)
							{
								std::function<void()> callback;
								{
									std::lock_guard lock(mutex_);
									callback = micButton_;
								}
								if(callback)
									callback();
							}
							break;
						}
						if(event.gbutton.button < 32)
						{
							const uint32_t bit = 1u << event.gbutton.button;
							if(down)
							{
								pad->physical |= bit;
								if(padsReachGame_.load(std::memory_order_relaxed))
									lastPadInputMs_.store(NowMs(), std::memory_order_relaxed);
							}
							else
							{
								pad->physical &= ~bit;
								pad->withheld &= ~bit;
							}
							dirty_ = true;
							TickMenuChord();
							// The matching release can already be next in the SDL queue.
							if(haveSink_)
								Publish();
						}
					}
					break;
				case SDL_EVENT_GAMEPAD_AXIS_MOTION:
					if(Pad *pad = FindPad(event.gaxis.which))
					{
						switch(event.gaxis.axis)
						{
							case SDL_GAMEPAD_AXIS_LEFTX:
								pad->axis[0] = event.gaxis.value;
								break;
							case SDL_GAMEPAD_AXIS_LEFTY:
								pad->axis[1] = event.gaxis.value;
								break;
							case SDL_GAMEPAD_AXIS_RIGHTX:
								pad->axis[2] = event.gaxis.value;
								break;
							case SDL_GAMEPAD_AXIS_RIGHTY:
								pad->axis[3] = event.gaxis.value;
								break;
							case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
								pad->l2 = static_cast<uint8_t>(std::clamp(event.gaxis.value >> 7, 0, 255));
								pad->withheldL2 = pad->withheldL2 && pad->l2 > kTriggerLeft;
								break;
							case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
								pad->r2 = static_cast<uint8_t>(std::clamp(event.gaxis.value >> 7, 0, 255));
								pad->withheldR2 = pad->withheldR2 && pad->r2 > kTriggerLeft;
								break;
							default:
								break;
						}
						// (a stick pushed or a trigger pulled for good: a controller lying on
						// the desk reports small values of its own all the time)
						if((event.gaxis.value > 12000 || event.gaxis.value < -12000) && padsReachGame_.load(std::memory_order_relaxed))
							lastPadInputMs_.store(NowMs(), std::memory_order_relaxed);
						dirty_ = true;
						if(haveSink_ && (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
						{
							TickMenuChord();
							Publish();
						}
					}
					break;
				case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
				case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
				case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
					if(Pad *pad = FindPad(event.gtouchpad.which))
					{
						const int finger = event.gtouchpad.finger;
						if(finger >= 0 && finger < 2)
						{
							auto &slot = pad->fingers[finger];
							if(event.type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP)
							{
								slot.down = false;
								slot.id = -1;
							}
							else
							{
								if(!slot.down)
								{
									slot.id = static_cast<int8_t>(touchIdNext_);
									touchIdNext_ = (touchIdNext_ + 1) & 0x7f;
								}
								slot.down = true;
								slot.x = event.gtouchpad.x;
								slot.y = event.gtouchpad.y;
							}
							dirty_ = true;
							if(haveSink_ && event.type != SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION)
								Publish();
						}
					}
					break;
				case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
					if(Pad *pad = FindPad(event.gsensor.which))
					{
						if(!pad->motion)
							break;
						const auto timestampUs = static_cast<uint32_t>(event.gsensor.sensor_timestamp / 1000);
						if(event.gsensor.sensor == SDL_SENSOR_ACCEL)
						{
							for(int i = 0; i < 3; i++)
								pad->accel[i] = event.gsensor.data[i] / kGravity;
							psr_motion_accel(pad->motion, pad->accel[0], pad->accel[1], pad->accel[2], timestampUs);
						}
						else if(event.gsensor.sensor == SDL_SENSOR_GYRO)
						{
							for(int i = 0; i < 3; i++)
								pad->gyro[i] = event.gsensor.data[i];
							psr_motion_gyro(pad->motion, pad->gyro[0], pad->gyro[1], pad->gyro[2], timestampUs);
						}
						dirty_ = true;
					}
					break;
				default:
					break;
			}
			got = SDL_PollEvent(&event);
		}

		// Send the latest sticks, motion and touch position together, before
		// outbound rumble or other device work can block the input thread.
		if(haveSink_ && dirty_)
			Publish();

		std::vector<std::function<void()>> tasks;
		{
			std::lock_guard lock(mutex_);
			tasks.swap(tasks_);
		}
		for(auto &task : tasks)
			task();

		TickTaps();
		TickHaptics();
		const int64_t now = NowMs();
		TickMenuChord();
		TickNav(now);
		TickDpadChord(now);
		for(Pad *pad : pads_)
		{
			if(pad->rumbleTestUntilMs && now >= pad->rumbleTestUntilMs)
			{
				pad->rumbleTestUntilMs = 0;
				ApplyRumble(*pad, 0, 0);
			}
		}

		bool mouseStickActive, mouseGyroMoved;
		{
			std::lock_guard lock(mutex_);
			mouseStickActive = keyboardMouseEnabled_ && tuning_.mouseMode == "rightStick"
					&& (mouseAccumX_ != 0 || mouseAccumY_ != 0 || mouseStickX_ != 0 || mouseStickY_ != 0);
			mouseGyroMoved = keyboardMouseEnabled_ && tuning_.mouseMode == "gyro" && (mouseAccumX_ != 0 || mouseAccumY_ != 0);
		}
		// A swipe made with the D-pad moves on with time, like the mouse stick and
		// like a movement of the mouse told as the controller's motion.
		if(dirty_ || mouseStickActive || mouseGyroMoved || mouseGyroBusy_ || dpadTouchId_ >= 0)
			Publish();
		if(testing)
			EmitTestSnapshots();

		if(controllersChanged || now - lastInfoRefreshMs_ > 5000)
		{
			lastInfoRefreshMs_ = now;
			std::function<void()> callback;
			{
				std::lock_guard lock(mutex_);
				const size_t previousCount = infos_.size();
				std::vector<ControllerInfo> previous = infos_;
				RefreshInfoLocked();
				bool differs = controllersChanged || previousCount != infos_.size();
				for(size_t i = 0; !differs && i < infos_.size(); i++)
					differs = previous[i].batteryPct != infos_[i].batteryPct || previous[i].charging != infos_[i].charging;
				if(differs)
					callback = controllersChanged_;
			}
			controllersChanged = false;
			if(callback)
				callback();
		}
	}

	if(watching)
		SDL_RemoveEventWatch(SignalInputThread, &wake);
	for(Pad *pad : pads_)
	{
		if(pad->dualsense || pad->edge)
		{
			const uint8_t clear[10] = {};
			SendTriggerEffects(*pad, 0x05, clear, 0x05, clear);
			SendDualSenseRumble(*pad, 0, 0);
		}
		if(pad->motion)
			psr_motion_destroy(pad->motion);
		SDL_CloseGamepad(pad->gamepad);
		delete pad;
	}
	pads_.clear();
	ready_ = false;
	SDL_Quit();
}

} // namespace psr
