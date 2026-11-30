// Native regression check for short controller presses queued together during a stream.
// Build the psr_input_check CMake target and run psr_input_check.exe.
#include "input/InputHub.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <stdexcept>

namespace {

using namespace std::chrono_literals;

void Check(bool ok, const char *message)
{
	if(!ok)
		throw std::runtime_error(message);
}

struct Capture
{
	std::mutex mutex;
	std::condition_variable changed;
	std::deque<psr_controller_state> states;

	void Record(const psr_controller_state &state)
	{
		std::lock_guard lock(mutex);
		states.push_back(state);
		changed.notify_one();
	}

	psr_controller_state Next()
	{
		std::unique_lock lock(mutex);
		Check(changed.wait_for(lock, 2s, [this] { return !states.empty(); }), "Timed out waiting for controller state");
		const auto state = states.front();
		states.pop_front();
		return state;
	}
};

SDL_Event Button(SDL_JoystickID id, bool down)
{
	SDL_Event event{};
	event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
	event.gbutton.which = id;
	event.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
	event.gbutton.down = down;
	return event;
}

SDL_Event Axis(SDL_JoystickID id, SDL_GamepadAxis axis, Sint16 value)
{
	SDL_Event event{};
	event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
	event.gaxis.which = id;
	event.gaxis.axis = static_cast<Uint8>(axis);
	event.gaxis.value = value;
	return event;
}

SDL_Event Touch(SDL_JoystickID id, bool down)
{
	SDL_Event event{};
	event.type = down ? SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN : SDL_EVENT_GAMEPAD_TOUCHPAD_UP;
	event.gtouchpad.which = id;
	event.gtouchpad.x = 0.5f;
	event.gtouchpad.y = 0.25f;
	return event;
}

void WaitForController(psr::InputHub &hub, SDL_JoystickID id)
{
	const auto deadline = std::chrono::steady_clock::now() + 2s;
	do
	{
		const auto controllers = hub.Controllers();
		if(controllers.size() == 1 && controllers.front().id == static_cast<int>(id))
			return;
		SDL_Delay(5);
	} while(std::chrono::steady_clock::now() < deadline);
	throw std::runtime_error("Virtual gamepad was not opened");
}

void CheckInput()
{
	// This check only opens the virtual device, even on a PC used for playing.
	for(auto hint : { SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_DIRECTINPUT,
			SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_WGI, SDL_HINT_JOYSTICK_GAMEINPUT })
		SDL_SetHintWithPriority(hint, "0", SDL_HINT_OVERRIDE);

	Capture capture;
	psr::InputHub hub;
	Check(hub.Start(), "SDL failed to start");
	SDL_VirtualJoystickDesc pad{};
	SDL_INIT_INTERFACE(&pad);
	pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
	pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
	pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
	pad.name = "Distalink input check";
	const SDL_JoystickID id = SDL_AttachVirtualJoystick(&pad);
	Check(id && SDL_IsGamepad(id), "Failed to attach virtual gamepad");
	WaitForController(hub, id);

	psr::InputTuning tuning;
	tuning.deadzoneLeft = 0;
	// Exercise both a button and a trigger with a non-default role.
	tuning.remap[SDL_GAMEPAD_BUTTON_SOUTH] = PSR_BUTTON_BOX;
	tuning.remapL2 = psr::kPadR2;
	hub.SetTuning(tuning);
	hub.SetGameInputEnabled(true, false);
	const auto sink = [&capture](const psr_controller_state &s) { capture.Record(s); };
	hub.SetStateSink(sink);
	Check(capture.Next().buttons == 0, "Stream should begin at rest");

	// PeepEvents puts all of these on the queue under one SDL lock. The release
	// is already waiting when the input thread handles the press.
	SDL_Event burst[] = { Button(id, true), Button(id, true), Button(id, false),
		Axis(id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767), Axis(id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0),
		Touch(id, true), Touch(id, false), Touch(id, true), Touch(id, false),
		Axis(id, SDL_GAMEPAD_AXIS_LEFTX, 16000), Axis(id, SDL_GAMEPAD_AXIS_LEFTY, -8000) };
	const int count = static_cast<int>(std::size(burst));
	Check(SDL_PeepEvents(burst, count, SDL_ADDEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == count, "Failed to queue input batch");
	Check(capture.Next().buttons == PSR_BUTTON_BOX, "Remapped button press missing");
	Check(capture.Next().buttons == 0, "Button was duplicated or its release was lost");
	const auto trigger = capture.Next();
	Check(trigger.l2 == 0 && trigger.r2 == 255, "Remapped trigger press missing");
	Check(capture.Next().r2 == 0, "Trigger release missing");
	const auto finger = capture.Next().touches[0];
	Check(finger.id >= 0 && finger.x == 959 && finger.y == 269, "PS5 touch position incorrect");
	Check(capture.Next().touches[0].id < 0, "First finger lift missing");
	const auto nextFinger = capture.Next().touches[0];
	Check(nextFinger.id >= 0 && nextFinger.id != finger.id, "New touch reused a held finger");
	Check(capture.Next().touches[0].id < 0, "Second finger lift missing");
	const auto stick = capture.Next();
	Check(stick.left_x > 15000 && stick.left_y < -7000, "Stick axes did not arrive together");

	auto press = Button(id, true);
	Check(SDL_PushEvent(&press) && capture.Next().buttons == PSR_BUTTON_BOX, "Held button missing");
	hub.SetGameInputEnabled(false, false);
	const auto muted = capture.Next();
	Check(muted.buttons == 0 && muted.left_x == 0 && muted.left_y == 0, "Disabling input left controls held");
	hub.SetGameInputEnabled(true, false);
	Check(capture.Next().buttons == PSR_BUTTON_BOX, "Held button missing after input resumed");

	hub.SetStateSink(nullptr);
	hub.SetStateSink(sink);
	Check(capture.Next().buttons == PSR_BUTTON_BOX, "Fresh stream did not receive the current state");
	Check(SDL_DetachVirtualJoystick(id), "Failed to unplug virtual gamepad");
	const auto unplugged = capture.Next();
	Check(unplugged.buttons == 0 && unplugged.left_x == 0 && unplugged.left_y == 0, "Unplugging left a control held");
	hub.TapButton(PSR_BUTTON_OPTIONS, 40);
	Check(capture.Next().buttons == PSR_BUTTON_OPTIONS && capture.Next().buttons == 0, "Timed button did not press and release");

	const SDL_JoystickID replugged = SDL_AttachVirtualJoystick(&pad);
	Check(replugged != 0, "Failed to reattach virtual gamepad");
	WaitForController(hub, replugged);
	SDL_Joystick *joystick = SDL_GetJoystickFromID(replugged);
	Check(joystick && SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true), "Virtual button input failed");
	Check(capture.Next().buttons == PSR_BUTTON_BOX, "Reconnected gamepad did not send its mapped press");
	Check(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false), "Virtual button release failed");
	Check(capture.Next().buttons == 0, "Reconnected gamepad did not send its release");
}

} // namespace

int main()
{
	try
	{
		CheckInput();
		std::puts("Streaming controller input checks passed");
		return 0;
	}
	catch(const std::exception &error)
	{
		std::fprintf(stderr, "Streaming controller input check failed: %s\n", error.what());
		return 1;
	}
}
