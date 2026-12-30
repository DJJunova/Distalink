// Native regression check for short controller presses queued together during a stream.
// Build the psr_input_check CMake target and run psr_input_check.exe.
#include "input/InputHub.h"
#include "input/MouseGyro.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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

	/// Waits until nothing more comes, and checks that what came was the state at
	/// rest. Setting the sink can publish that state twice: once for a task the
	/// hub had taken just before (the sink is already there when it publishes),
	/// once for the sink's own task, which asks for a state whatever was sent. A
	/// second one arriving late would be read as the answer to the next input.
	void Settle()
	{
		std::unique_lock lock(mutex);
		while(changed.wait_for(lock, 100ms, [this] { return !states.empty(); }))
		{
			Check(states.front().buttons == 0, "Stream should stay at rest until an input comes");
			states.pop_front();
		}
	}

	/// All that came so far.
	std::vector<psr_controller_state> All()
	{
		std::lock_guard lock(mutex);
		std::vector<psr_controller_state> all(states.begin(), states.end());
		states.clear();
		return all;
	}

	/// The next state that fits, leaving out the ones before it.
	psr_controller_state NextWhere(const std::function<bool(const psr_controller_state &)> &fits, const char *message)
	{
		const auto deadline = std::chrono::steady_clock::now() + 2s;
		std::unique_lock lock(mutex);
		for(;;)
		{
			while(!states.empty())
			{
				const auto state = states.front();
				states.pop_front();
				if(fits(state))
					return state;
			}
			Check(changed.wait_until(lock, deadline, [this] { return !states.empty(); }), message);
		}
	}
};

/// The mouse as the controller's gyroscope, on its own clock: what a game adds up
/// from the speeds it reads once per picture must be the angle the hand made.
void CheckMouseGyro()
{
	using psr::MouseGyro;
	const double window = 1.0e6 / 60.0;
	const double perCount = MouseGyro::kRadiansPerCount;

	// ---- a steady movement: 2 counts to the right every 2 ms for 400 ms
	for(int phase = 0; phase < 8; phase++)
	{
		MouseGyro gyro;
		MouseGyro::Motion motion;
		double seen = 0, heading = 0;
		int64_t nextRead = 1000 + phase * 2083; // the game reads the controller every 16.667 ms
		bool busy = true;
		for(int64_t now = 0; now < 700000; now += 2000)
		{
			const double dx = now < 400000 ? 2.0 : 0.0;
			busy = gyro.Update(dx, 0.0, now, 100, window, motion);
			while(nextRead <= now)
			{
				seen += motion.gyro[1] * (window / 1.0e6);
				nextRead += 16667;
			}
			heading = 2.0 * std::atan2(motion.orient[1], motion.orient[3]);
			Check(motion.gyro[0] == 0.0f && motion.gyro[2] == 0.0f, "A sideways movement turned the controller another way");
			Check(motion.accel[0] == 0.0f && motion.accel[1] == 1.0f && motion.accel[2] == 0.0f, "The pretend controller is not level");
		}
		const double made = -400.0 * perCount; // 200 updates of 2 counts, to the right
		Check(!busy && motion.gyro[1] == 0.0f, "The controller did not come to rest");
		Check(std::fabs(heading - made) < 1.0e-4, "The controller does not point where the mouse went");
		Check(std::fabs(seen - made) < std::fabs(made) * 0.04, "The speeds a game reads do not add up to the movement");
	}

	// ---- one short movement, wherever the game's reading falls: read once (a
	// reading that falls right where the movement ends can catch it twice or miss
	// it, which the many readings of a real gesture even out)
	{
		const double made = -150.0 * perCount;
		double total = 0;
		int exact = 0;
		const int phases = 64;
		for(int phase = 0; phase < phases; phase++)
		{
			MouseGyro gyro;
			MouseGyro::Motion motion;
			double seen = 0;
			int64_t nextRead = phase * 260;
			for(int64_t now = 0; now < 120000; now += 500)
			{
				gyro.Update(now == 20000 ? 150.0 : 0.0, 0.0, now, 100, window, motion);
				while(nextRead <= now)
				{
					seen += motion.gyro[1] * (window / 1.0e6);
					nextRead += 16667;
				}
			}
			total += seen;
			if(std::fabs(seen - made) < std::fabs(made) * 0.01)
				exact++;
			Check(std::fabs(seen) <= std::fabs(made) * 2.01, "A short movement was counted more than twice");
		}
		Check(exact >= phases * 9 / 10, "A short movement is not read once nearly wherever the reading falls");
		Check(std::fabs(total / phases - made) < std::fabs(made) * 0.05, "Short movements do not add up on average");
	}

	// ---- up and down: a speed only, the controller stays level
	{
		MouseGyro gyro;
		MouseGyro::Motion motion;
		gyro.Update(0.0, 40.0, 0, 100, window, motion); // towards the player: the aim goes down
		Check(motion.gyro[0] < 0.0f && motion.gyro[1] == 0.0f, "Mouse down did not turn the nose down");
		Check(motion.orient[0] == 0.0f && motion.orient[1] == 0.0f && motion.orient[2] == 0.0f && motion.orient[3] == 1.0f,
				"An up and down movement tipped the controller over");
		gyro.Update(0.0, -40.0, 1000, 200, window, motion); // twice the sensitivity: twice the angle back
		Check(motion.gyro[0] > 0.0f, "Sensitivity does not scale the movement");
	}

	// ---- a flick faster than any controller turns: capped, then caught up
	{
		MouseGyro gyro;
		MouseGyro::Motion motion;
		double heading = 0, previous = 0, turned = 0;
		bool busy = true;
		for(int64_t now = 0; now < 2000000 && busy; now += 2000)
		{
			busy = gyro.Update(now == 0 ? -12000.0 : 0.0, 0.0, now, 100, window, motion);
			Check(std::fabs(motion.gyro[1]) <= MouseGyro::kMaxRate * 1.001, "The controller turns faster than it can");
			heading = 2.0 * std::atan2(motion.orient[1], motion.orient[3]);
			turned += std::remainder(heading - previous, 2.0 * 3.14159265358979323846);
			previous = heading;
		}
		Check(!busy, "A flick never ends");
		Check(std::fabs(turned - 12000.0 * perCount) < 1.0e-3, "A flick lost part of its angle");
	}
}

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
	capture.Settle();

	// PeepEvents puts all of these on the queue under one SDL lock. The release
	// is already waiting when the input thread handles the press.
	SDL_Event burst[] = { Button(id, true), Button(id, true), Button(id, false),
		Axis(id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767), Axis(id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0),
		Touch(id, true), Touch(id, false), Touch(id, true), Touch(id, false),
		Axis(id, SDL_GAMEPAD_AXIS_LEFTX, 16000), Axis(id, SDL_GAMEPAD_AXIS_LEFTY, -8000) };
	const int count = static_cast<int>(std::size(burst));
	Check(SDL_PeepEvents(burst, count, SDL_ADDEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == count, "Failed to queue input batch");
	const auto pressed = capture.Next();
	if(pressed.buttons != PSR_BUTTON_BOX)
	{
		// (says what came instead)
		static char text[200];
		std::snprintf(text, sizeof(text), "Remapped button press missing (buttons %#x, l2 %d, r2 %d, left %d %d, right %d %d, touch %d)",
				pressed.buttons, pressed.l2, pressed.r2, pressed.left_x, pressed.left_y, pressed.right_x, pressed.right_y, pressed.touches[0].id);
		throw std::runtime_error(text);
	}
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
	const int64_t played = hub.LastGameInputMs();
	Check(played > 0, "A button of the game does not count as the player being there");
	hub.SetGameInputEnabled(false, false);
	const auto muted = capture.Next();
	Check(muted.buttons == 0 && muted.left_x == 0 && muted.left_y == 0, "Disabling input left controls held");
	// A controller used for something else while the game does not get it (the
	// window is behind the others) is not the player coming back to the game.
	std::this_thread::sleep_for(40ms);
	auto release = Button(id, false);
	auto again = Button(id, true);
	Check(SDL_PushEvent(&release) && SDL_PushEvent(&again), "Failed to queue a button press");
	std::this_thread::sleep_for(150ms);
	Check(hub.LastGameInputMs() == played, "A button that did not reach the game counted as the player being back");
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

	// ---- the controller in the interface (a menu over the game)
	{
		std::mutex mutex;
		std::vector<std::pair<std::string, bool>> asked;
		hub.SetNavSink([&](const char *action, bool repeated, float) {
			std::lock_guard lock(mutex);
			asked.emplace_back(action, repeated);
		});
		const auto take = [&] {
			std::lock_guard lock(mutex);
			return std::exchange(asked, {});
		};
		const auto only = [&](const char *action, const char *message) {
			const auto got = take();
			Check(got.size() == 1 && got[0].first == action && !got[0].second, message);
		};
		// (what is held when the menu opens was pressed for the game)
		Check(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true), "Virtual button input failed");
		Check(capture.Next().buttons == PSR_BUTTON_BOX, "Held button missing");
		hub.SetGameInputEnabled(false, false);
		hub.SetNavEnabled(true);
		Check(capture.Next().buttons == 0, "A menu over the game left a button held in it");
		std::this_thread::sleep_for(120ms);
		Check(take().empty(), "A button held for the game pressed something in the menu");
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
		std::this_thread::sleep_for(60ms);
		Check(take().empty(), "Releasing a button of the game pressed something in the menu");
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
		std::this_thread::sleep_for(60ms);
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
		std::this_thread::sleep_for(60ms);
		only("accept", "One press is not one press in the menu");
		// (a direction held goes on by itself, after a moment)
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
		std::this_thread::sleep_for(200ms);
		only("down", "A direction repeats too soon, or was not told");
		std::this_thread::sleep_for(600ms);
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
		std::this_thread::sleep_for(60ms);
		const auto repeated = take();
		Check(repeated.size() >= 3 && repeated.size() <= 8, "A direction held does not repeat at its pace");
		for(const auto &one : repeated)
			Check(one.first == "down" && one.second, "What a direction repeats is not itself");
		std::this_thread::sleep_for(300ms);
		Check(take().empty(), "A direction goes on after its release");
		// (the left stick is a direction, once per push)
		SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 30000);
		std::this_thread::sleep_for(80ms);
		SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 16000); // (not back yet)
		std::this_thread::sleep_for(80ms);
		SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
		std::this_thread::sleep_for(80ms);
		// (on a computer that is very busy the push can last long enough to repeat)
		auto steps = take();
		std::erase_if(steps, [](const auto &one) { return one.second; });
		Check(steps.size() == 1 && steps[0].first == "right", "One push of the stick is not one step");
		// (the button that closes the menu is not played by the game)
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true);
		std::this_thread::sleep_for(60ms);
		only("back", "The button that goes back was not told");
		// (a finger rests on a trigger meanwhile, and the other one is pulled; both are R2 here)
		const auto pull = [joystick](SDL_GamepadAxis trigger, int amount) { SDL_SetJoystickVirtualAxis(joystick, trigger, static_cast<Sint16>(amount * 257 - 32768)); };
		pull(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 25);
		pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 255);
		std::this_thread::sleep_for(60ms);
		take();
		capture.Settle();
		// (in the application's order: for a moment both are allowed, and a state can go out then)
		hub.SetGameInputEnabled(true, false);
		std::this_thread::sleep_for(60ms);
		hub.SetNavEnabled(false);
		std::this_thread::sleep_for(60ms);
		take(); // (a trigger held repeats, as long as the interface has it)
		for(const psr_controller_state &state : capture.All())
			Check(state.buttons == 0 && state.l2 == 0 && state.r2 < 40, "The button that closed the menu reached the game");
		pull(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 255);
		capture.NextWhere([](const psr_controller_state &s) { return s.r2 > 200; }, "A trigger that was only touched stays dead in the game");
		pull(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
		pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
		std::this_thread::sleep_for(60ms);
		capture.Settle(); // (nothing but the state at rest)
		pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 255);
		capture.NextWhere([](const psr_controller_state &s) { return s.r2 > 200; }, "The game does not get the trigger back");
		pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
		std::this_thread::sleep_for(60ms);
		capture.Settle();
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, false);
		std::this_thread::sleep_for(60ms);
		capture.Settle();
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true);
		Check(capture.NextWhere([](const psr_controller_state &s) { return s.buttons != 0; }, "The game does not get the button back").buttons == PSR_BUTTON_MOON,
				"The game does not get the button back");
		SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, false);
		Check(capture.Next().buttons == 0, "The button stayed held in the game");
		Check(take().empty(), "The interface goes on hearing of the game's buttons");
		hub.SetNavSink(nullptr);
	}

	// ---- the mouse as the controller's gyroscope, through the hub
	tuning.mouseMode = "gyro";
	tuning.mouseSensitivity = 100;
	tuning.mouseGyroWindowMs = 17;
	hub.SetTuning(tuning);
	hub.SetGameInputEnabled(true, true);
	hub.MouseMove(200, 0); // to the right
	const auto turning = capture.NextWhere([](const psr_controller_state &s) { return s.gyro_y < -0.5f; }, "The mouse did not turn the controller");
	Check(turning.gyro_x == 0.0f && turning.accel_y == 1.0f, "The pretend controller is not level");
	const auto turned = capture.NextWhere([](const psr_controller_state &s) { return s.gyro_y == 0.0f && s.orient_y != 0.0f; },
			"The controller did not come to rest after the mouse stopped");
	const double heading = 2.0 * std::atan2(turned.orient_y, turned.orient_w);
	Check(std::fabs(heading + 200.0 * psr::MouseGyro::kRadiansPerCount) < 1.0e-3, "The controller does not point where the mouse went");
	hub.MouseButton(0, true);
	Check(capture.NextWhere([](const psr_controller_state &s) { return s.r2 == 255; }, "The left mouse button does not fire").gyro_y == 0.0f,
			"A click moved the aim");
	hub.MouseButton(0, false);
	// The game gives the mouse back: nothing of it stays in what is sent.
	hub.SetGameInputEnabled(true, false);
	const auto released = capture.NextWhere([](const psr_controller_state &s) { return s.orient_w == 1.0f && s.r2 == 0; },
			"Releasing the mouse left the controller turned");
	Check(released.gyro_y == 0.0f && released.orient_y == 0.0f, "Releasing the mouse left the controller turned");
}

} // namespace

int main()
{
	try
	{
		CheckMouseGyro();
		std::puts("Mouse as gyroscope checks passed");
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
