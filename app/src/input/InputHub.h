#pragma once

#include "input/MouseGyro.h"
#include "psr_core.h"
#include "util/Json.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SDL_Gamepad;

namespace psr {

/// A full press of a trigger, next to the PSR_BUTTON_* bits in a button map.
inline constexpr uint32_t kPadL2 = 1u << 16;
inline constexpr uint32_t kPadR2 = 1u << 17;

/// One keyboard key acting as a part of the controller.
struct KeyBind
{
	enum class Kind : uint8_t { Button, Axis, L2, R2 };
	uint16_t scan = 0; // make code, 0xE0xx for extended keys
	Kind kind = Kind::Button;
	uint32_t value = 0; // PSR_BUTTON_* bit, or the stick direction (0..7)
	bool operator==(const KeyBind &) const = default;
};

/// What every physical button sends when nothing was remapped, by SDL button number.
std::array<uint32_t, 32> DefaultPadRemap();

/// Live-tunable input options (see the "input", "haptics" settings).
struct InputTuning
{
	/// Keyboard layout (see InputHub::ApplyKeyBindings); empty: the built-in one.
	std::vector<KeyBind> keys;
	/// What each physical button sends, by SDL button number: PSR_BUTTON_* bits,
	/// kPadL2 / kPadR2 for a full trigger press, 0 for nothing.
	std::array<uint32_t, 32> remap = DefaultPadRemap();
	/// What the analog triggers drive: kPadL2 / kPadR2 (analog), or a button.
	uint32_t remapL2 = kPadL2;
	uint32_t remapR2 = kPadR2;
	/// Buttons that open the quick menu when pressed together; 0: none.
	uint32_t menuChord = PSR_BUTTON_L1 | PSR_BUTTON_R1 | PSR_BUTTON_L3 | PSR_BUTTON_R3;
	/// The D-pad slides a finger over the touchpad instead of pressing.
	bool dpadTouch = false;
	/// Buttons that switch the D-pad between its two roles; 0: it always swipes.
	uint32_t dpadTouchChord = PSR_BUTTON_L1 | PSR_BUTTON_R1;
	int dpadTouchSpeed = 30; // touchpad units per 10 ms

	int deadzoneLeft = 5;
	int deadzoneRight = 5;
	std::string curve = "linear"; // linear, precise, fast
	bool invertLeftY = false;
	bool invertRightY = false;
	bool swapSticks = false;
	int triggerDeadzone = 0;
	int rumblePercent = 100;
	bool triggerEffects = true;
	bool motion = true;
	bool touchpad = true;
	bool lightbar = true;
	bool buttonsByPosition = false;
	bool background = false;
	bool keyboard = true;
	std::string mouseMode = "off"; // off, rightStick, gyro (the controller's motion sensor), touchpad
	int mouseSensitivity = 100;
	/// With the mouse as the gyroscope: how long a movement is spread over, the
	/// length of one picture of the game (see MouseGyro).
	int mouseGyroWindowMs = 17;
	std::string hapticsMode = "rumble"; // rumble (the console's haptics played as rumble), off
	int hapticsIntensity = 100;
};

struct ControllerInfo
{
	int id = 0;
	std::string name;
	std::string kind;       // dualsense, dualsense_edge, dualshock4, xbox, switch, generic
	std::string connection; // usb, bluetooth, unknown
	int batteryPct = -1;
	bool charging = false;
	bool rumble = false;
	bool triggerEffects = false;
	bool touchpad = false;
	bool motion = false;
	bool led = false;
};

/// A key or mouse event decoded from Windows raw input.
struct RawEvent
{
	enum class Kind { None, Key, MouseMove, MouseButton, MouseWheel } kind = Kind::None;
	uint16_t scanCode = 0; // make code, 0xE0xx for extended keys
	uint16_t virtualKey = 0;
	bool down = false;
	int dx = 0;
	int dy = 0;
	int button = 0; // 0 left, 1 right, 2 middle
};

/// What one raw input packet holds: a mouse packet can carry several button
/// changes and a movement at once.
struct RawEvents
{
	RawEvent items[4];
	int count = 0;
	const RawEvent *begin() const { return items; }
	const RawEvent *end() const { return items + count; }
};

/// Controllers (through SDL), keyboard and mouse, merged into the single
/// controller state the console expects, plus everything the console sends
/// back to the controller: rumble, adaptive triggers, light bar, haptics.
///
/// SDL lives on its own thread; the public methods are safe from any thread.
class InputHub
{
public:
	using StateSink = std::function<void(const psr_controller_state &)>;

	InputHub();
	~InputHub();

	/// Starts the SDL thread. wait: until SDL (gamepad + audio) is ready, and the
	/// result says whether it is. Without waiting the answer is always true: what
	/// is asked meanwhile is kept for the thread, and Ready() tells when SDL is up
	/// (the application starts its interface during that time).
	bool Start(bool wait = true);
	void Stop();
	/// SDL is initialised: sound devices can be listed and opened.
	bool Ready() const { return ready_; }

	void SetTuning(const InputTuning &tuning);
	/// Fills tuning.keys from the "keyboard.bindings" setting: { action: KeyboardEvent.code }.
	static void ApplyKeyBindings(const json &map, InputTuning &tuning);
	/// Fills the button map from the "input.remap" setting: { button: what it sends }.
	static void ApplyPadRemap(const json &map, InputTuning &tuning);
	/// "l1r1l3r3", "l3r3", "shareOptions", "l1r1" as PSR_BUTTON_* bits; 0 for anything else.
	static uint32_t ChordMask(const std::string &preset);
	/// Receives every new merged state, on the SDL thread. Null when not streaming.
	void SetStateSink(StateSink sink);
	/// Touchpad coordinates differ between PS5 and PS4.
	void SetPs5(bool ps5);
	/// false: controller input is ignored (window in the background, a menu is open...).
	void SetGameInputEnabled(bool controllers, bool keyboardMouse);

	// ---- from the console
	void Rumble(uint8_t left, uint8_t right);
	void TriggerEffects(uint8_t typeLeft, const uint8_t *left, uint8_t typeRight, const uint8_t *right);
	void SetLed(uint8_t red, uint8_t green, uint8_t blue);
	void SetPlayerIndex(int index);
	void SetHapticIntensity(int intensity);
	void SetTriggerIntensity(int intensity);
	void ResetMotion();
	void PushHaptics(const uint8_t *pcm, size_t size);
	/// End of a stream: stop rumble and release the triggers.
	void StopFeedback();

	// ---- keyboard and mouse (decoded by ParseRawInput)
	static RawEvents ParseRawInput(HRAWINPUT input);
	void KeyboardKey(uint16_t scanCode, bool down);
	/// Whether a key (by scan code) plays a part of the controller.
	bool KeyBound(uint16_t scanCode);
	void MouseMove(int dx, int dy);
	void MouseButton(int button, bool down);
	/// Normalised pointer position inside the picture, for the touchpad mouse mode.
	void MousePosition(float x, float y);
	void ReleaseKeyboardAndMouse();
	/// Presses a button for a moment (interface buttons such as PS or Share).
	void TapButton(uint32_t button, int milliseconds = 120);
	void HoldButton(uint32_t button, bool down);

	// ---- for the interface
	std::vector<ControllerInfo> Controllers();
	void RumbleTest(int id);
	/// While set, receives a snapshot of each controller about 30 times a second.
	void SetTestSink(std::function<void(const json &)> sink);
	/// Called on the SDL thread when a controller is plugged or unplugged.
	void SetControllersChanged(std::function<void()> callback);
	/// A sound output device was plugged in or removed (called on the SDL thread).
	void SetAudioOutputsChanged(std::function<void()> callback);
	/// The DualSense microphone button was pressed.
	void SetMicButton(std::function<void()> callback);
	void SetMicLed(bool muted);
	/// The menu combination (InputTuning::menuChord) was pressed: opens the quick
	/// menu from the controller. Called on the SDL thread.
	void SetMenuChord(std::function<void()> callback);
	/// The PS button (the Xbox button) is pressed in the game, on a controller or from the
	/// keyboard: the console's own menu is about to cover the picture. SDL thread.
	void SetHomePressed(std::function<void()> callback);
	/// The controllers move through the interface: what they ask of it, by name ("up", "down",
	/// "left", "right", "accept", "back", "extra", "more", "previous", "next", "pageUp",
	/// "pageDown", "menu", and "scroll" with how far the right stick is pushed, -1 to 1).
	/// again: the button is still held (directions and the like repeat; "back" once, when it is
	/// held for most of a second). SDL thread.
	using NavSink = std::function<void(const char *action, bool again, float amount)>;
	void SetNavSink(NavSink sink);
	/// The window is in front and no game has the controllers: they are the interface's. What is
	/// held at that moment is not meant for it, nor for the game when it takes them back.
	void SetNavEnabled(bool enabled);
	/// The D-pad changed role during a stream (true: it now swipes). SDL thread.
	void SetDpadTouchChanged(std::function<void(bool)> callback);
	/// What the console makes the controller do, for whoever shows it on screen or
	/// watches for it: the two motors from 0 to 1 (left: the heavy one, right: the
	/// light one; PS5 haptics played as rumble count for both), and whether a
	/// controller in the player's hands is rendering it (false: nothing vibrates,
	/// or the player is on the keyboard and the mouse). Called on the SDL thread,
	/// each time one of the three changes.
	using RumbleSink = std::function<void(float left, float right, bool felt)>;
	void SetRumbleSink(RumbleSink sink);
	/// When the player last did something meant for the game, on a controller or
	/// on the keyboard and the mouse (GetTickCount64 milliseconds; 0: never).
	int64_t LastGameInputMs() const;

private:
	struct Pad;

	void ThreadMain();
	void Post(std::function<void()> task);
	void Wake();
	void AddPad(uint32_t joystickId);
	void RemovePad(uint32_t joystickId);
	void ConfigureMotion(Pad &pad);
	Pad *FindPad(uint32_t joystickId);
	void RefreshInfoLocked();
	void Publish();
	void SendDualSenseRumble(Pad &pad, uint8_t left, uint8_t right);
	void SendTriggerEffects(Pad &pad, uint8_t typeLeft, const uint8_t *left, uint8_t typeRight, const uint8_t *right);
	void ApplyRumble(Pad &pad, uint16_t low, uint16_t high);
	uint8_t DualSenseIntensityByte() const;
	void TickHaptics();
	void NotifyRumble();
	bool RumbleFelt() const;
	void TickTaps();
	void TickDpadChord(int64_t now);
	void TickMenuChord();
	void TickNav(int64_t now);
	void WithholdHeld();
	uint32_t MappedButtons(const Pad &pad) const;
	uint32_t EffectiveButtons(const Pad &pad) const;
	void RecomputeKeyStateLocked();
	void EmitTestSnapshots();

	std::thread thread_;
	std::atomic<bool> running_{ false };
	std::atomic<bool> ready_{ false };
	uint32_t wakeEvent_ = 0;

	std::mutex mutex_; // tasks_, tuning_, sinks, kbm state, infos_
	std::condition_variable idleWake_;
	std::vector<std::function<void()>> tasks_;
	bool over_ = false;  // (under mutex_) nothing will run them any more
	bool tuned_ = false; // (the thread's) the settings reached it
	InputTuning tuning_;
	StateSink sink_;
	std::function<void(const json &)> testSink_;
	std::function<void()> controllersChanged_;
	std::function<void()> audioOutputsChanged_;
	std::function<void()> micButton_;
	std::function<void()> menuChord_;
	std::function<void(bool)> dpadTouchChanged_;
	std::function<void()> homePressed_;
	NavSink navSink_;
	bool navEnabled_ = false;
	RumbleSink rumbleSink_;
	std::vector<ControllerInfo> infos_;
	bool ps5_ = true;
	bool controllersEnabled_ = true;
	bool keyboardMouseEnabled_ = false;

	// keyboard / mouse as a controller. What is sent is derived from what is held
	// (keys by scan code, mouse buttons): two keys bound to the same button keep it
	// pressed until both are released.
	std::vector<uint16_t> heldKeys_;
	bool mouseDown_[3] = {};
	uint32_t keyButtons_ = 0;
	bool keyAxis_[8] = {}; // lx-, lx+, ly-, ly+, rx-, rx+, ry-, ry+
	bool keyL2_ = false;
	bool keyR2_ = false;
	uint32_t heldButtons_ = 0;
	struct Tap
	{
		uint32_t button;
		int64_t untilMs;
	};
	std::vector<Tap> taps_;
	double mouseAccumX_ = 0;
	double mouseAccumY_ = 0;
	float mouseStickX_ = 0;
	float mouseStickY_ = 0;
	bool mouseTouching_ = false;
	bool mouseTouchClick_ = false;
	int64_t mouseStickUs_ = 0; // when the mouse movement was last turned into a deflection
	float mouseX_ = 0.5f;
	float mouseY_ = 0.5f;
	int8_t mouseTouchId_ = -1;

	// haptics converted to rumble
	std::deque<uint16_t> hapticStrengths_;
	bool hapticRumbleOn_ = false;
	int64_t lastHapticTickMs_ = 0;

	// What the console asks of the controller right now (SDL thread), and what the
	// rumble sink was last told.
	float consoleRumble_[2] = {};
	float hapticLevel_ = 0;
	float toldRumble_[2] = { -1.0f, -1.0f };
	bool toldFelt_ = false;
	// Who the player is using: the last thing done on a controller, and on the
	// keyboard or the mouse (any thread). Only what reaches the game counts: a
	// controller used for something else while the window is behind is not the
	// player coming back to the stream.
	std::atomic<int64_t> lastPadInputMs_{ 0 };
	std::atomic<int64_t> lastKbmInputMs_{ 0 };
	std::atomic<bool> padsReachGame_{ false };

	// SDL thread only
	InputTuning live_; // the tuning as last seen by this thread
	bool haveSink_ = false;
	bool motionEnabled_ = false;
	// The mouse as the controller's motion sensor ("gyro" role)
	MouseGyro mouseGyro_;
	MouseGyro::Motion mouseMotion_;
	bool mouseGyroOn_ = false;   // the motion sent is the mouse's
	bool mouseGyroBusy_ = false; // a movement is still being told
	int64_t mouseGyroUs_ = 0;    // when the mouse was last turned into motion
	// D-pad acting as a finger on the touchpad
	bool dpadSwipeMode_ = false;
	int64_t dpadChordSinceMs_ = 0;
	bool dpadChordFired_ = false;
	bool menuChordHeld_ = false;
	// Moving through the interface
	bool navOn_ = false;
	uint32_t navHeld_ = 0;       // what was held at the last turn (see TickNav)
	uint32_t navRepeats_ = 0;    // the one of them that repeats
	int navTimes_ = 0;           // how many times it has
	int64_t navNextMs_ = 0;      // when it does again
	int64_t navScrollMs_ = 0;
	int64_t navUsedMs_ = 0;      // when a controller last did something
	bool liveTriggerEffects_ = true;
	int8_t dpadTouchId_ = -1;
	float dpadTouchX_ = 0;
	float dpadTouchY_ = 0;
	int64_t dpadTouchTickMs_ = 0;
	int64_t dpadTouchEndAtMs_ = 0;
	std::vector<Pad *> pads_;
	psr_controller_state lastState_{};
	bool haveLastState_ = false;
	bool dirty_ = true;
	uint8_t touchIdNext_ = 0;
	int hapticIntensity_ = PSR_INTENSITY_STRONG;
	int triggerIntensity_ = PSR_INTENSITY_STRONG;
	int64_t lastTestEmitMs_ = 0;
	int64_t lastInfoRefreshMs_ = 0;
};

} // namespace psr
