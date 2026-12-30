// Checks, on made-up figures, the parts of Distalink that are plain logic and need neither a
// console nor a graphics card:
//  - the detector of the game's own cadence, which frame generation follows (render/Cadence);
//  - the lookout, which watches a stream nobody is looking at (app/StreamWatch);
//  - how the pictures of the stream come and wait for their turn (render/ArrivalPace);
//  - the pacer that shows each picture at a refresh of the display chosen for it (render/DisplayPacer),
//    alone, then with all that the renderer's thread does around it (pacing_rig.h);
//  - what each refresh of the display shows with frame generation (render/MotionTimeline);
//  - what the graphics card is given to do when NVIDIA's networks make the pictures (render/NetworkPlan);
//  - the colour tables read from .cube files (render/ColorTable);
//  - the watch kept on NVIDIA Reflex's wait, which must never hold the stream back (render/ReflexWatch);
//  - the picture behind the interface: which are worth keeping, how dark the shades must be for
//    words to be read on them (render/Backdrop), and their files (app/Scenes, util/Picture);
//  - what is chosen among the formats of a capture card, what makes one, what becomes of its
//    pixels and how its missing pictures are counted (capture/CaptureFormats);
//  - which file is taken for DLSS 5's library, and on which cards (app/Dlss5File).
// Built on demand: cmake --build <build folder> --target psr_logic_check
#include "pacing_rig.h"

#include "app/Dlss5File.h"
#include "app/Scenes.h"
#include "app/StreamWatch.h"
#include "capture/CaptureFormats.h"
#include "render/Backdrop.h"
#include "render/Cadence.h"
#include "render/ColorTable.h"
#include "render/DisplayPacer.h"
#include "render/MotionTimeline.h"
#include "render/NetworkPlan.h"
#include "render/RefreshClock.h"
#include "render/ReflexWatch.h"
#include "util/Picture.h"

#include <windows.h>
// (words of its own that are names here)
#undef near
#undef far

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

void Check(bool condition, const std::string &message)
{
	if(!condition)
		throw std::runtime_error(message);
}

/// The same figures at every run.
struct Random
{
	uint32_t state = 12345;

	double Next() // 0 to 1
	{
		state = state * 1664525u + 1013904223u;
		return static_cast<double>(state >> 8) / 16777216.0;
	}
	/// value, give or take `spread` of it
	double Around(double value, double spread) { return value * (1.0 + spread * (2.0 * Next() - 1.0)); }
};

// ------------------------------------------------------------------ the game's cadence

using psr::CadenceDetector;
using Kind = CadenceDetector::Kind;

/// A game that shows one new picture in `ratio` of the stream's: what each picture
/// of the stream differs by from the one before.
struct Game
{
	int ratio = 2;
	double newLevel = 0.5, newSpread = 0.2;
	double repeatLevel = 0.0001, repeatSpread = 0.5;
	int phase = 0;
	Random random;

	double New() { return random.Around(newLevel, newSpread); }
	double Repeat() { return random.Around(repeatLevel, repeatSpread); }
	/// The next picture: its figure, and whether it is a new one.
	std::pair<double, bool> Next()
	{
		const bool isNew = phase == 0;
		phase = (phase + 1) % ratio;
		return { isNew ? New() : Repeat(), isNew };
	}
};

/// Feeds pictures of the game until the cadence is found and the last picture fed
/// is a new one. Returns how many it took to find it.
int Lock(CadenceDetector &detector, Game &game, const char *what)
{
	int lockedAt = -1;
	for(int i = 0; i < 200; i++)
	{
		const auto [change, isNew] = game.Next();
		detector.Feed(change);
		if(lockedAt < 0 && detector.Locked())
			lockedAt = i + 1;
		if(lockedAt >= 0 && isNew)
			return lockedAt;
	}
	throw std::runtime_error(std::string(what) + ": cadence not found");
}

/// Feeds `count` pictures of the game: the cadence must hold and every picture
/// must be taken for what it is.
void Follow(CadenceDetector &detector, Game &game, int count, const char *what)
{
	for(int i = 0; i < count; i++)
	{
		const auto [change, isNew] = game.Next();
		const Kind kind = detector.Feed(change);
		Check(detector.Locked(), std::string(what) + ": cadence lost (" + detector.LostBecause() + ")");
		Check((kind == Kind::New) == isNew, std::string(what) + ": picture " + std::to_string(i) + " taken for the wrong kind");
		Check(detector.Following(), std::string(what) + ": cadence not followed");
	}
}

void CheckCadenceFound(int ratio)
{
	const std::string what = "game at one picture in " + std::to_string(ratio);
	CadenceDetector detector;
	Game game;
	game.ratio = ratio;
	const int lockedAt = Lock(detector, game, what.c_str());
	Check(lockedAt <= 40, what + ": found after " + std::to_string(lockedAt) + " pictures, more than 40");
	Check(detector.Ratio() == ratio, what + ": found as one picture in " + std::to_string(detector.Ratio()));
	Follow(detector, game, 600, what.c_str());

}

void CheckNoCadence()
{
	// A game at the stream's own rate: every picture is new.
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 2000; i++)
		{
			Check(detector.Feed(random.Around(0.5, 0.3)) == Kind::New, "full rate: a picture taken for a copy");
			Check(!detector.Locked(), "full rate: a cadence found where there is none");
		}
	}
	// The same with motion of every size, from very slow to very fast.
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 4000; i++)
		{
			detector.Feed(0.01 * std::pow(100.0, random.Next()));
			Check(!detector.Locked(), "varied motion: a cadence found where there is none");
		}
	}
	// A fixed screen: nothing moves, there is nothing to follow.
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 2000; i++)
		{
			detector.Feed(random.Around(0.0001, 0.5));
			Check(!detector.Locked(), "fixed screen: a cadence found where there is none");
		}
	}
	// A game at 45 pictures per second in a stream at 60: three new, one copy. Not a
	// regular cadence, but every picture is taken for what it is once the scene moves.
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 2000; i++)
		{
			const bool copy = i % 4 == 3;
			const Kind kind = detector.Feed(copy ? random.Around(0.0001, 0.5) : random.Around(0.5, 0.2));
			Check(!detector.Locked(), "three pictures in four: taken for a cadence");
			if(i >= 20)
				Check((kind == Kind::Repeat) == copy, "three pictures in four: picture " + std::to_string(i) + " taken for the wrong kind");
		}
	}
	// A game at 60 that misses a picture now and then (and the copies of a real console,
	// which the encoder retouches a little).
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 4000; i++)
		{
			const bool copy = i > 40 && i % 97 == 5;
			const Kind kind = detector.Feed(copy ? random.Around(0.008, 0.9) : random.Around(2.0, 0.7));
			Check((kind == Kind::Repeat) == copy, "a picture missed now and then: picture " + std::to_string(i) + " taken for the wrong kind");
		}
	}
	// Motion that slows down to a stop, picture by picture: none is taken for a copy while
	// it can still be seen (a quarter of a step of an 8-bit picture, more or less).
	{
		CadenceDetector detector;
		for(int i = 0; i < 60; i++)
			detector.Feed(2.0);
		for(double change = 2.0; change > 0.021; change *= 0.7)
			Check(detector.Feed(change) == Kind::New, "motion that slows down: a picture that differs by " + std::to_string(change) + " taken for a copy");
	}
}

void CheckCadenceHardCases()
{
	// Film grain: the encoder never sends the same picture twice, a copy differs
	// from its original by a sixth of what a new picture does.
	{
		CadenceDetector detector;
		Game game;
		game.newLevel = 0.6;
		game.newSpread = 0.1;
		game.repeatLevel = 0.1;
		game.repeatSpread = 0.1;
		Lock(detector, game, "grain");
		Follow(detector, game, 600, "grain");
	}
	// Right after a key picture the encoder retouches a copy far more than usual
	// (here a fifth of what a new picture differs by, a thousand times a usual
	// copy): that alone is not the game changing pace.
	{
		CadenceDetector detector;
		Game game;
		Lock(detector, game, "key picture");
		Check(detector.Feed(0.1) == Kind::Repeat, "key picture: a retouched copy taken for a new picture");
		game.phase = 0;
		Check(detector.Locked(), "key picture: cadence lost");
		Follow(detector, game, 200, "key picture");
	}
	// The game goes up to the stream's rate: the cadence is given up within a
	// tenth of a second (not at the first picture that comes early: see below).
	{
		CadenceDetector detector;
		Game game;
		Lock(detector, game, "faster game");
		int after = 0;
		while(detector.Locked() && after < 20)
		{
			detector.Feed(game.New());
			after++;
		}
		Check(!detector.Locked() && after <= 5, "faster game: cadence still followed after " + std::to_string(after) + " pictures");
		for(int i = 0; i < 600; i++)
		{
			detector.Feed(game.New());
			Check(!detector.Locked(), "faster game: cadence found again where there is none");
		}
		// ... and comes down again: found within three quarters of a second.
		game.phase = 0;
		int needed = 0;
		while(!detector.Locked() && needed < 200)
		{
			detector.Feed(game.Next().first);
			needed++;
		}
		Check(detector.Locked() && needed <= 45, "slower game: cadence found after " + std::to_string(needed) + " pictures, more than 45");
		Check(detector.Ratio() == 2, "slower game: wrong cadence");
	}
	// A game that does not keep its pace to the picture: every so often a picture
	// comes one slot late and the next one on time (N c c N N c ...: a gap of
	// three, then a gap of one), or one comes a slot early. The cadence is found
	// all the same, and kept through every slip.
	for(int every = 12; every <= 25; every += 13)
	{
		CadenceDetector detector;
		Game game;
		const std::string what = "a slip every " + std::to_string(every) + " pictures of the game";
		int locked = -1;
		// (the pattern, picture of the stream by picture: true for a new one)
		std::vector<bool> pattern;
		for(int g = 0; g < 400; g++)
		{
			if(g % every == every - 1)
			{
				// late, then the next one on time
				pattern.insert(pattern.end(), { true, false, false, true });
				g++;
			}
			else
				pattern.insert(pattern.end(), { true, false });
		}
		int lostAfterLock = 0;
		for(size_t i = 0; i < pattern.size(); i++)
		{
			detector.Feed(pattern[i] ? game.New() : game.Repeat());
			if(locked < 0 && detector.Locked())
				locked = static_cast<int>(i);
			else if(locked >= 0 && !detector.Locked())
				lostAfterLock++;
		}
		Check(locked >= 0 && locked <= 120, what + ": cadence " + (locked < 0 ? "never found" : "found after " + std::to_string(locked) + " pictures"));
		Check(lostAfterLock == 0, what + ": cadence given up for " + std::to_string(lostAfterLock) + " pictures (" + detector.LostBecause() + ")");
		Check(detector.Ratio() == 2, what + ": wrong cadence");
	}
	// Pictures the display never saw (it was busy): the cadence is counted across
	// them. Whatever the missing picture was, the one after it shows something new.
	for(int skipAt = 36; skipAt <= 37; skipAt++)
	{
		CadenceDetector detector;
		Game game;
		Lock(detector, game, "pictures never seen");
		for(int i = 0; i < 900; i++)
		{
			if(i % skipAt == skipAt - 1)
			{
				game.Next(); // never seen
				game.Next(); // the one after it: its figure is against the last one seen
				Check(detector.Feed(game.New(), 1) == Kind::New, "pictures never seen: the picture after the hole taken for a copy");
			}
			else
			{
				const auto [change, isNew] = game.Next();
				Check((detector.Feed(change) == Kind::New) == isNew, "pictures never seen: picture taken for the wrong kind");
			}
			Check(detector.Locked(), std::string("pictures never seen: cadence lost (") + detector.LostBecause() + ")");
		}
	}
	// The game shows a fixed screen for two seconds, then moves again: the
	// cadence is kept, but nothing is announced while nothing comes.
	{
		CadenceDetector detector;
		Game game;
		Lock(detector, game, "pause");
		for(int i = 0; i < 120; i++)
		{
			Check(detector.Feed(game.Repeat()) == Kind::Repeat, "pause: a fixed picture taken for a new one");
			Check(detector.Locked(), "pause: cadence lost");
			if(i >= 1)
				Check(!detector.Following(), "pause: a new picture still announced on a fixed screen");
		}
		game.phase = 0;
		Follow(detector, game, 200, "after the pause");
	}
	// Pictures that cannot be measured: counted as the cadence says for half a
	// second, then the cadence is no longer known.
	{
		CadenceDetector detector;
		Game game;
		Lock(detector, game, "no measurement");
		Check(detector.Missed() == Kind::Repeat && detector.Missed() == Kind::New, "no measurement: the cadence is not counted on");
		for(int i = 0; i < 40 && detector.Locked(); i++)
			detector.Missed();
		Check(!detector.Locked(), "no measurement: cadence kept without any figure");
	}
}

// ------------------------------------------------------------------ the lookout

using psr::StreamWatch;
using Reason = StreamWatch::Reason;

/// A picture as the renderer's probe hands it over: `changed` of its cells (0 to 1,
/// from the top) in another colour, the whole at `brightness`.
std::vector<uint8_t> Picture(double changed, double brightness = 1.0)
{
	std::vector<uint8_t> bgra(static_cast<size_t>(StreamWatch::kWidth) * StreamWatch::kHeight * 4);
	const size_t cells = bgra.size() / 4;
	const auto first = static_cast<size_t>(std::lround(changed * static_cast<double>(cells)));
	for(size_t cell = 0; cell < cells; cell++)
	{
		const bool other = cell < first;
		bgra[cell * 4] = static_cast<uint8_t>((other ? 200 : 60) * brightness);
		bgra[cell * 4 + 1] = static_cast<uint8_t>((other ? 40 : 90) * brightness);
		bgra[cell * 4 + 2] = static_cast<uint8_t>((other ? 220 : 120) * brightness);
		bgra[cell * 4 + 3] = 255;
	}
	return bgra;
}

struct Watching
{
	StreamWatch watch;
	int64_t now = 100000;

	explicit Watching(const StreamWatch::Config &config) { watch.Arm(config, now); }

	/// A quarter of a second later, with this picture (when given) and this sound.
	Reason Step(const std::vector<uint8_t> *picture, float sound = 0.0f)
	{
		now += 250;
		if(picture)
			watch.Picture(picture->data(), StreamWatch::kWidth, StreamWatch::kHeight, StreamWatch::kWidth * 4);
		return watch.Tick(now, sound);
	}
};

void CheckWatchRumble()
{
	StreamWatch::Config config;
	config.pictureShare = 0;
	{
		Watching w(config);
		w.watch.Rumble(0.8f);
		Check(w.Step(nullptr) == Reason::None, "rumble: counted during the first second");
		for(int i = 0; i < 8; i++)
			Check(w.Step(nullptr) == Reason::None, "rumble: an alert without any vibration");
		w.watch.Rumble(0.05f);
		Check(w.Step(nullptr) == Reason::None, "rumble: a faint vibration counted");
		w.watch.Rumble(0.5f);
		Check(w.Step(nullptr) == Reason::Rumble, "rumble: not seen");
		Check(!w.watch.Armed(), "rumble: the lookout goes on after its alert");
		w.watch.Rumble(0.9f);
		Check(w.Step(nullptr) == Reason::None, "rumble: a second alert from a lookout that is over");
	}
	{
		config.rumble = false;
		config.sound = true;
		Watching w(config);
		for(int i = 0; i < 8; i++)
		{
			w.watch.Rumble(1.0f);
			Check(w.Step(nullptr, 0.3f) == Reason::None, "rumble: counted though not asked for");
		}
	}
}

void CheckWatchSound()
{
	StreamWatch::Config config;
	config.rumble = false;
	config.pictureShare = 0;
	config.sound = true;
	// Music all along: never an alert.
	{
		Watching w(config);
		for(int i = 0; i < 80; i++)
			Check(w.Step(nullptr, 0.2f) == Reason::None, "sound: an alert though the sound never stopped");
	}
	// Two seconds of silence are not a silence yet.
	{
		Watching w(config);
		for(int i = 0; i < 8; i++)
			Check(w.Step(nullptr, 0.0f) == Reason::None, "sound: an alert during silence");
		for(int i = 0; i < 8; i++)
			Check(w.Step(nullptr, 0.2f) == Reason::None, "sound: a short silence counted");
		// Then a real one (over three seconds), and sound again: on its second sample.
		for(int i = 0; i < 14; i++)
			Check(w.Step(nullptr, 0.001f) == Reason::None, "sound: an alert during silence");
		Check(w.Step(nullptr, 0.01f) == Reason::None, "sound: a faint noise counted as sound");
		Check(w.Step(nullptr, 0.2f) == Reason::None, "sound: a single sample counted");
		Check(w.Step(nullptr, 0.2f) == Reason::Sound, "sound: its return not seen");
		Check(!w.watch.Armed(), "sound: the lookout goes on after its alert");
	}
}

void CheckWatchPicture()
{
	StreamWatch::Config config;
	config.rumble = false;
	config.pictureShare = 0.3;
	const auto still = Picture(0.0), half = Picture(0.5), dim = Picture(0.0, 0.6), fifth = Picture(0.2), quarter = Picture(0.25);

	// A waiting screen, then another screen.
	{
		Watching w(config);
		for(int i = 0; i < 20; i++)
			Check(w.Step(&still) == Reason::None, "picture: an alert on a fixed screen");
		Check(w.watch.PictureDecided() && w.watch.PictureWatched(), "picture: a fixed screen should be watched");
		// (a flash: one sample only)
		Check(w.Step(&half) == Reason::None, "picture: a single sample counted");
		Check(w.Step(&still) == Reason::None, "picture: a flash counted as a change");
		// (the console dims a screen nobody touches)
		for(int i = 0; i < 8; i++)
			Check(w.Step(&dim) == Reason::None, "picture: a dimmed screen counted as a change");
		// (a fifth of the picture: under the share asked for)
		for(int i = 0; i < 8; i++)
			Check(w.Step(&fifth) == Reason::None, "picture: a small change counted");
		Check(w.Step(&half) == Reason::None, "picture: a single sample counted");
		Check(w.Step(&half) == Reason::Picture, "picture: the change not seen");
		Check(!w.watch.Armed(), "picture: the lookout goes on after its alert");
	}
	// A screen that moves by itself as much as what is waited for cannot be watched:
	// better no alert than one every few seconds.
	{
		Watching w(config);
		for(int i = 0; i < 20; i++)
			Check(w.Step(i % 2 ? &quarter : &still) == Reason::None, "picture: an alert on a screen that moves by itself");
		Check(w.watch.PictureDecided() && !w.watch.PictureWatched(), "picture: a screen that moves by itself should not be watched");
		for(int i = 0; i < 8; i++)
			Check(w.Step(&half) == Reason::None, "picture: an alert from a picture that is not watched");
	}
	// Brightness alone is not a change; a different picture is.
	Check(StreamWatch::ChangedShare(std::vector<uint8_t>(StreamWatch::kWidth * StreamWatch::kHeight * 3, 100),
				  std::vector<uint8_t>(StreamWatch::kWidth * StreamWatch::kHeight * 3, 60)) == 0.0,
			"picture: a darker picture counted as a change");
}

// ------------------------------------------------------------------ the display's clock

using psr::RefreshClock;

double Chance(int i, uint32_t kind);

/// The times Windows gives for the display's refreshes: one per picture of a 60
/// pictures per second stream, of which `lateShare` are late by 0.3 to `lateMostUs`.
struct Readings
{
	double periodUs = 4166.79;
	double startUs = 123456789.0;
	double lateShare = 0.0;
	double lateMostUs = 1500.0;
	double noiseUs = 15.0;
	int every = 4; // refreshes from one reading to the next

	/// The i-th reading, and the refresh it stands for.
	double True(int i) const { return startUs + static_cast<double>(i) * every * periodUs; }
	double Given(int i) const
	{
		double time = True(i) + noiseUs * (Chance(i, 21) - 0.5);
		if(Chance(i, 22) < lateShare)
			time += 300.0 + (lateMostUs - 300.0) * Chance(i, 23);
		else if(Chance(i, 25) < earlyShare)
			time -= 70.0 + 180.0 * Chance(i, 26);
		return time;
	}
	double earlyShare = 0.0; // readings 0.07 to 0.25 ms before their refresh
};

void CheckRefreshClock()
{
	// ---- exact readings: a grid after a few of them, the period to a hundredth of a microsecond
	{
		Readings readings;
		readings.noiseUs = 0.0;
		RefreshClock clock;
		clock.Reset(1.0e6 / 240.0);
		Check(!clock.Valid(), "clock: a grid before any reading");
		for(int i = 0; i < 200; i++)
		{
			clock.Read(readings.Given(i));
			Check(clock.Valid() == (i >= 5), "clock: a grid is told from six readings");
			if(clock.Valid())
			{
				Check(std::fabs(clock.RefreshUs() - readings.True(i)) < 5.0, "clock: exact readings, a refresh off the grid");
				Check(clock.Snap(readings.Given(i)) == clock.RefreshUs(), "clock: an exact reading stands for another refresh than its own");
			}
		}
		Check(std::fabs(clock.PeriodUs() - readings.periodUs) < 0.01, "clock: the period of exact readings is " + std::to_string(clock.PeriodUs()));
		// (how far from the grid a reading is: on it, after it, before it)
		Check(std::fabs(clock.OffGrid(readings.True(199))) < 5.0 && std::fabs(clock.OffGrid(readings.True(199) + 700.0) - 700.0) < 5.0
						&& std::fabs(clock.OffGrid(readings.True(199) - 300.0) + 300.0) < 5.0 && std::fabs(clock.OffGrid(readings.True(150) + 1000.0) - 1000.0) < 5.0,
				"clock: how far a reading is from the grid is not told right");
		// (the same reading again changes nothing)
		const double before = clock.RefreshUs();
		clock.Read(readings.Given(199));
		Check(clock.RefreshUs() == before, "clock: the same reading twice moved the grid");
	}
	// ---- a display that runs at 59.94 Hz, which Windows calls 60 or 59: the period
	// is found, and no grid is claimed before it is
	for(int said = 59; said <= 60; said++)
	{
		Readings readings;
		readings.periodUs = 1.0e6 / 59.94;
		readings.every = 1;
		RefreshClock clock;
		clock.Reset(1.0e6 / said);
		for(int i = 0; i < 300; i++)
		{
			clock.Read(readings.Given(i));
			if(clock.Valid())
				Check(std::fabs(clock.RefreshUs() - readings.True(i)) < 60.0, "clock: a display said to run at " + std::to_string(said) + " Hz, the grid is off by "
						+ std::to_string(clock.RefreshUs() - readings.True(i)) + " at reading " + std::to_string(i));
			if(i >= 12)
				Check(clock.Valid(), "clock: no grid for a display said to run at " + std::to_string(said) + " Hz");
		}
		Check(std::fabs(clock.PeriodUs() - readings.periodUs) < 0.5, "clock: the period of a display said to run at " + std::to_string(said) + " Hz is " + std::to_string(clock.PeriodUs()));
	}
	// ---- the same for a 240 Hz display that runs at 239.76 (called 239), read every fourth refresh
	{
		Readings readings;
		readings.periodUs = 1.0e6 / 239.76;
		RefreshClock clock;
		clock.Reset(1.0e6 / 239.0);
		for(int i = 0; i < 300; i++)
		{
			clock.Read(readings.Given(i));
			if(clock.Valid())
				Check(std::fabs(clock.RefreshUs() - readings.True(i)) < 60.0, "clock: a display said to run at 239 Hz, the grid is off by " + std::to_string(clock.RefreshUs() - readings.True(i)));
			if(i >= 12)
				Check(clock.Valid(), "clock: no grid for a display said to run at 239 Hz");
		}
		Check(std::fabs(clock.PeriodUs() - readings.periodUs) < 0.2, "clock: the period of a display said to run at 239 Hz is " + std::to_string(clock.PeriodUs()));
	}
	// ---- a busy system: one reading in ten late by 0.3 to 1.5 ms. The grid stays
	// where the exact ones are, also when the reading just made is a late one, and a
	// late reading stands for the refresh before it.
	for(int rate = 0; rate < 2; rate++)
	{
		Readings readings;
		readings.lateShare = 0.1;
		// (and one in twenty a little early: that is not a reading late by nearly a whole refresh)
		readings.earlyShare = 0.05;
		if(rate == 1)
		{
			readings.periodUs = 1.0e6 / 60.0;
			readings.every = 1;
		}
		RefreshClock clock;
		clock.Reset(readings.periodUs * 1.00003);
		double worst = 0.0;
		int late = 0;
		for(int i = 0; i < 2000; i++)
		{
			const double given = readings.Given(i);
			clock.Read(given);
			if(i < 30)
				continue;
			Check(clock.Valid(), "clock: no grid on a busy system");
			worst = std::max(worst, std::fabs(clock.RefreshUs() - readings.True(i)));
			if(given - readings.True(i) > 200.0)
				late++;
			Check(std::fabs(clock.Snap(given) - readings.True(i)) < 40.0, "clock: a reading stands for another refresh than its own (" + std::to_string(clock.Snap(given) - readings.True(i)) + ")");
		}
		Check(late > 100, "clock: the test has no late readings");
		Check(worst < 40.0, "clock: late readings moved the grid by " + std::to_string(worst));
		Check(std::fabs(clock.PeriodUs() - readings.periodUs) < 0.05, "clock: late readings changed the period to " + std::to_string(clock.PeriodUs()));
	}
	// ---- a reading late by more than half a refresh (2.6 ms of 4.2): still the refresh before it
	{
		Readings readings;
		RefreshClock clock;
		clock.Reset(1.0e6 / 240.0);
		for(int i = 0; i < 100; i++)
			clock.Read(readings.Given(i));
		clock.Read(readings.True(100) + 2600.0);
		Check(clock.Valid() && std::fabs(clock.RefreshUs() - readings.True(100)) < 40.0, "clock: a very late reading moved the grid by " + std::to_string(clock.RefreshUs() - readings.True(100)));
		Check(std::fabs(clock.Snap(readings.True(100) + 2600.0) - readings.True(100)) < 40.0, "clock: a very late reading stands for another refresh");
	}
	// ---- readings that are on no grid (a display that refreshes when pictures come): no clock
	{
		RefreshClock clock;
		clock.Reset(1.0e6 / 240.0);
		double time = 5000000.0;
		int valid = 0;
		for(int i = 0; i < 400; i++)
		{
			time += 14000.0 + 5000.0 * Chance(i, 24);
			clock.Read(time);
			if(i >= 20 && clock.Valid())
				valid++;
		}
		Check(valid == 0, "clock: a grid found in readings that have none (" + std::to_string(valid) + " times)");
	}
	// ---- a silence, time that goes back: a new start, the grid found again from six readings
	{
		Readings readings;
		RefreshClock clock;
		clock.Reset(1.0e6 / 240.0);
		for(int i = 0; i < 100; i++)
			clock.Read(readings.Given(i));
		// (two seconds later, the display's refreshes are elsewhere: its mode was set anew)
		Readings later = readings;
		later.startUs = readings.True(100) + 2000000.0 + 1777.0;
		for(int i = 0; i < 20; i++)
		{
			clock.Read(later.Given(i));
			Check(clock.Valid() == (i >= 5), "clock: after a silence, a grid is told from six readings again");
			if(clock.Valid())
				Check(std::fabs(clock.RefreshUs() - later.True(i)) < 40.0, "clock: after a silence, the old grid is still in use");
		}
		clock.Read(later.True(0) - 500000.0);
		Check(!clock.Valid(), "clock: a grid kept although time went back");
	}
	// ---- no period known: no clock
	{
		Readings readings;
		RefreshClock clock;
		clock.Reset(0.0);
		for(int i = 0; i < 50; i++)
			clock.Read(readings.Given(i));
		Check(!clock.Valid(), "clock: a grid without a period to start from");
	}
}

// ------------------------------------------------------------------ in step with the display

using psr::DisplayPacer;

/// A display as Windows shows pictures on it: what a refresh shows is settled `cutoff`
/// before it, from the presentations made by then; it is on screen `depth` refreshes
/// later (one when Windows composes the desktop, none when a picture goes straight to
/// the display).
struct Screen
{
	double periodUs = 1.0e6 / 240.0;
	double cutoffUs = 450.0;
	double offsetUs = 1234.0;
	int depth = 1;

	double Refresh(double number) const { return offsetUs + number * periodUs; }
	/// When a presentation made at `at` is on screen.
	double Shown(double at) const { return Refresh(std::ceil((at + cutoffUs - offsetUs) / periodUs)) + depth * periodUs; }
	/// What the program is told of its refreshes: the time of one of them, a few back.
	DisplayPacer::Clock ClockAt(double now) const
	{
		DisplayPacer::Clock clock;
		clock.periodUs = periodUs;
		clock.refreshUs = Refresh(std::floor((now - offsetUs) / periodUs) - 3.0);
		clock.valid = true;
		return clock;
	}
};

/// A stream played on a screen: what came of it.
struct Played
{
	int pictures = 0;
	int usual = 0;       // refreshes most pictures stayed
	int uneven = 0;      // pictures that stayed another count
	int hitches = 0;     // ...two refreshes or more away from it
	double delayUs = 0;  // from ready to on screen, on average
	double longestHoldUs = 0;
	std::vector<int> stayed;

	double UnevenShare() const { return pictures > 0 ? static_cast<double>(uneven) / pictures : 0.0; }
	/// The same over the pictures from `first` on (counted among those kept: after the warm-up).
	double UnevenShareFrom(size_t first) const
	{
		int off = 0, all = 0;
		for(size_t i = first; i < stayed.size(); i++, all++)
			off += stayed[i] != usual ? 1 : 0;
		return all > 0 ? static_cast<double>(off) / all : 1.0;
	}
};

struct Stream
{
	double fps = 59.94;
	double jitterUs = 500.0; // each picture comes late by something between nothing and this
	double workUs = 1200.0;  // from its arrival to the graphics card being done with it
	int count = 3000;
	/// More lateness for picture i, in microseconds; a negative value: that picture never comes.
	std::function<double(int)> trouble;
	/// What the screen does to a presentation of picture i, on top of its own rule
	/// (refreshes later; a fraction: a screen that follows no clock).
	std::function<double(int, Random &)> screenTrouble;
	/// How long before a refresh Windows settles what it shows, for picture i (when
	/// it is not always the screen's own figure: a desktop busy at times).
	std::function<double(int)> cutoff;
	/// How many refreshes after the one that settled it a picture is on screen, for
	/// picture i (when it is not always the screen's own figure: Windows changes the
	/// way to the display as it sees fit).
	std::function<int(int)> depth;
	/// Picture i is put on screen at once, wherever in a refresh that is (Windows does
	/// so now and then, a few pictures in a row).
	std::function<bool(int)> atOnce;
	/// Called after picture i with the pacer as it then is.
	std::function<void(int, const DisplayPacer &)> watch;
	/// The number of the first presentation (they are counted on 32 bits, and wrap round).
	uint32_t firstNumber = 0;
};

/// The pictures shown before the figures are kept: the rhythm is being found.
constexpr int kWarmUp = 150;

/// A number from 0 to 1 that goes with picture i, the same at every run (which
/// pictures the trouble of a test falls on).
double Chance(int i, uint32_t kind)
{
	uint32_t x = static_cast<uint32_t>(i) * 2654435761u + kind * 40503u + 12345u;
	x ^= x >> 15;
	x *= 2246822519u;
	x ^= x >> 13;
	x *= 3266489917u;
	x ^= x >> 16;
	return static_cast<double>(x & 0xFFFFFFu) / 16777216.0;
}

/// Plays the stream: with the pacer, or each picture as soon as it is ready.
Played Play(const Screen &given, const Stream &stream, bool paced, double capUs = 2000.0, DisplayPacer *shared = nullptr, bool validClock = true)
{
	Screen screen = given;
	DisplayPacer own;
	DisplayPacer &pacer = shared ? *shared : own;
	Random random;
	random.state = 777;
	const double interval = 1.0e6 / stream.fps;
	std::deque<double> arrivals;
	std::vector<double> shownAt;
	std::vector<bool> onGrid;
	std::vector<uint32_t> numbers;
	Played played;
	double delaySum = 0.0;
	int delays = 0;
	double lastShown = 0.0;
	double lastAt = 0.0;
	uint32_t number = stream.firstNumber;
	for(int i = 0; i < stream.count; i++)
	{
		const double more = stream.trouble ? stream.trouble(i) : 0.0;
		if(more < 0.0)
			continue; // (never comes)
		const double arrival = 50000.0 + i * interval + stream.jitterUs * random.Next() + more;
		// The stream's cadence as the renderer measures it: over the last arrivals.
		if(!arrivals.empty() && arrival - arrivals.back() > 100000.0)
			arrivals.clear();
		arrivals.push_back(arrival);
		while(arrivals.size() > 33)
			arrivals.pop_front();
		// (until four of them are in: the 60 pictures per second it starts from, whatever the stream's own)
		const double measured = arrivals.size() >= 4 ? (arrivals.back() - arrivals.front()) / static_cast<double>(arrivals.size() - 1) : 1.0e6 / 60.0;
		// (one picture at a time: the work on this one begins once the one before was handed over)
		const double ready = std::max(arrival, lastAt) + stream.workUs;
		if(stream.cutoff)
			screen.cutoffUs = stream.cutoff(i);
		if(stream.depth)
			screen.depth = stream.depth(i);
		DisplayPacer::Clock clock = screen.ClockAt(ready);
		clock.valid = validClock;
		double at = ready;
		if(paced)
		{
			const DisplayPacer::Plan plan = pacer.Schedule(static_cast<int64_t>(ready), measured, clock, capUs);
			Check(plan.presentAtUs >= static_cast<int64_t>(ready), "display: a picture handed over before it is ready");
			Check(plan.latchUs == 0.0 || static_cast<double>(plan.presentAtUs) < plan.latchUs, "display: a picture handed over after the refresh it is meant for");
			// (the wait for that instant is a few hundredths of a millisecond late; a few
			// tenths when the picture goes to the same refresh for a while yet: the
			// renderer then leaves it to the system's timer)
			at = static_cast<double>(plan.presentAtUs) + (plan.latestUs - plan.presentAtUs >= 800 ? 300.0 : 40.0) * random.Next();
			played.longestHoldUs = std::max(played.longestHoldUs, at - ready);
		}
		lastAt = at;
		double shown = screen.Shown(at);
		if(stream.screenTrouble)
			shown += stream.screenTrouble(i, random) * screen.periodUs;
		// (a refresh shows one picture: the next one waits for the following refresh)
		if(lastShown > 0.0 && shown < lastShown + screen.periodUs * 0.5)
			shown = lastShown + screen.periodUs;
		const bool offGrid = stream.atOnce && stream.atOnce(i);
		if(offGrid)
			shown = at + 250.0;
		if(paced)
		{
			pacer.Presented(number, static_cast<int64_t>(at));
			// The statistics tell of an earlier presentation, and not of every one.
			if(numbers.size() >= 2)
			{
				const size_t which = numbers.size() - 1 - (i % 3 == 0 ? 1 : 0);
				pacer.Shown(numbers[which], shownAt[which], screen.periodUs, onGrid[which]);
			}
			if(stream.watch)
				stream.watch(i, pacer);
		}
		numbers.push_back(number++);
		shownAt.push_back(shown);
		onGrid.push_back(!offGrid);
		if(lastShown > 0.0 && i >= kWarmUp)
		{
			played.stayed.push_back(static_cast<int>(std::lround((shown - lastShown) / screen.periodUs)));
			delaySum += shown - ready;
			delays++;
		}
		lastShown = shown;
	}
	std::vector<int> counts(64, 0);
	for(int stayed : played.stayed)
		counts[static_cast<size_t>(std::clamp(stayed, 0, 63))]++;
	for(int k = 0; k < 64; k++)
	{
		if(counts[static_cast<size_t>(k)] > counts[static_cast<size_t>(played.usual)])
			played.usual = k;
	}
	played.pictures = static_cast<int>(played.stayed.size());
	for(int stayed : played.stayed)
	{
		if(stayed != played.usual)
			played.uneven++;
		if(std::abs(stayed - played.usual) >= 2)
			played.hitches++;
	}
	played.delayUs = delays > 0 ? delaySum / delays : 0.0;
	return played;
}

std::string Share(const Played &played)
{
	return std::to_string(played.uneven) + " of " + std::to_string(played.pictures) + " uneven, delay " + std::to_string(static_cast<int>(played.delayUs)) + " us, longest hold "
			+ std::to_string(static_cast<int>(played.longestHoldUs)) + " us";
}

std::string Limits(const DisplayPacer &pacer)
{
	return "limits " + std::to_string(static_cast<int>(pacer.GetFigures().guardUs)) + " and " + std::to_string(static_cast<int>(pacer.GetFigures().afterUs)) + " us, rhythm taken anew "
			+ std::to_string(pacer.GetFigures().anew) + " times";
}

/// One line of the report: a stream as soon as ready, and in step with the display.
void Tell(const char *what, const Played &plain, const Played &paced)
{
	std::printf("  %-38s as soon as ready %5.2f %% uneven, in step %5.2f %% (%d hitches), %+.2f ms, longest hold %.2f ms\n", what, 100.0 * plain.UnevenShare(),
			100.0 * paced.UnevenShare(), paced.hitches, (paced.delayUs - plain.delayUs) / 1000.0, paced.longestHoldUs / 1000.0);
}

// ------------------------------------------------- the thread that shows the pictures

/// The pictures come in a bunch at first, the interval measured is wrong for half a second, and
/// DLSS is made at the twenty-eighth: the pacer once kept the largest lateness of that beginning
/// for good, and every picture was held until the next one called for the thread.
constexpr int kCame[] = { 0, 625, 684, 1405, 3304, 4522, 6307, 7885, 9568, 11503, 12976, 14904, 16542, 18334, 19747, 21494, 23015, 24712,
		26671, 28312, 30068, 31605, 32981, 34500, 36576, 37986, 39832, 41521, 44772, 44827, 46400, 48423, 49686, 51346,
		53102, 54628, 56212, 58336, 59911, 61739, 63030, 64692, 66444, 68141, 69785, 71304, 73064, 74899, 76297, 78114,
		79694, 81467, 83358, 84556, 86529, 87965, 90150, 91455, 92938, 94736, 96248, 97971, 99561, 101627, 103424, 104610,
		106279, 108360, 109760, 111459 };
constexpr int kWork[] = { 1654, 394, 520, 397, 483, 436, 426, 431, 429, 431, 434, 484, 430, 439, 431, 439, 440, 432, 448, 444, 481, 436, 441,
		443, 441, 442, 442, 4721, 1162, 816, 780, 762, 804, 828, 898, 817, 834, 890, 808, 837, 911, 838, 808, 818, 822, 787,
		899, 810, 819, 896, 816, 893, 794, 911, 822, 804, 848, 814, 1022, 888, 907, 858, 909, 830, 876, 870, 1013, 809, 836,
		767 };
constexpr int kRecorded = static_cast<int>(std::size(kCame));
static_assert(std::size(kWork) == std::size(kCame));
constexpr int kFirstClock = 8; // the first picture for which the display's refreshes were known

/// Many streams to play: body(0) to body(count - 1), a few at once. What each has to tell is
/// printed in their order, up to the first that fails.
void Each(size_t count, const std::function<std::string(size_t)> &body)
{
	std::vector<std::string> told(count);
	std::vector<std::exception_ptr> failed(count);
	std::atomic<size_t> next{ 0 };
	std::vector<std::thread> threads;
	for(unsigned i = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u); i > 0; i--)
	{
		threads.emplace_back([&] {
			for(size_t which = next++; which < count; which = next++)
			{
				try
				{
					told[which] = body(which);
				}
				catch(...)
				{
					failed[which] = std::current_exception();
				}
			}
		});
	}
	for(std::thread &thread : threads)
		thread.join();
	for(size_t i = 0; i < count; i++)
	{
		std::printf("%s", told[i].c_str());
		if(failed[i])
			std::rethrow_exception(failed[i]);
	}
}

/// "  what                    came", for the list the checks print.
std::string Line(const std::string &what, const std::string &came)
{
	return "  " + what + std::string(what.size() < 44 ? 45 - what.size() : 1, ' ') + came + "\n";
}

/// What the work on each picture takes, three in a hundred more or less.
std::function<double(int, double)> Work(double workUs)
{
	return [workUs](int i, double) {
		rig::Chance chance(static_cast<uint64_t>(i) + 5);
		return workUs * (0.97 + 0.06 * chance.Next());
	};
}

/// One of a few places the display's refreshes can have against the stream's pictures.
rig::Display DisplayAt(double hz, int place, int places)
{
	rig::Display display;
	display.parts = { { 0.0, hz } };
	display.offsetUs = 1000.0 + 1.0e6 / hz * place / places;
	display.depth = place & 1;
	return display;
}

std::string Name(const char *format, double a, double b = 0, double c = 0)
{
	char text[160];
	std::snprintf(text, sizeof(text), format, a, b, c);
	return text;
}

/// Pictures that take long to make, on a stream that comes irregularly: kept back for its place,
/// each one can make the next wait for the thread. That lateness is the program's own. Taken
/// for the stream's, it has the pictures held longer, which makes the next ones wait longer
/// still: started by a hitch, the motion stays a whole picture late, and uneven, for good.
void CheckOwnLateness()
{
	{
		// (a stream that begins badly, as it was recorded, then goes on as well as can be)
		rig::Window worst;
		for(int place = 0; place < 8; place++)
		{
			rig::Case stream;
			for(int i = 0; i < 1800; i++)
				stream.arrivals.push_back(50000.0 + (i < kRecorded ? kCame[i] * 10.0 : kCame[kRecorded - 1] * 10.0 + (i - kRecorded + 1) * 1.0e6 / 59.94));
			stream.work = [work = Work(8000.0)](int i, double at) { return i < kRecorded ? kWork[i] * 10.0 : work(i, at); };
			stream.display = DisplayAt(240.0, place * 2, 16);
			stream.clockFrom = stream.arrivals[kFirstClock];
			const rig::Window seen = rig::Look(stream, rig::Play(stream), 10.0e6, 30.0e6);
			worst.delayMs = std::max(worst.delayMs, seen.delayMs);
			worst.uneven = std::max(worst.uneven, seen.uneven);
		}
		std::printf("  a beginning as it was recorded: %.2f ms from arrival to screen, %.2f %% uneven at worst\n", worst.delayMs, 100.0 * worst.uneven);
		Check(worst.delayMs < 14.5 && worst.uneven < 0.02, "display: a stream that began badly never gets over it: " + rig::Tell(worst));
	}
	struct Load
	{
		double hz, workUs, jitterUs;
	};
	std::vector<Load> loads;
	for(const double hz : { 240.0, 165.0, 144.0, 120.0, 60.0 })
	{
		for(const double workUs : { 1200.0, 4000.0, 7500.0, 10000.0 })
		{
			for(const double jitterUs : { 500.0, 3000.0, 6000.0 })
				loads.push_back({ hz, workUs, jitterUs });
		}
	}
	Each(loads.size(), [&loads](size_t which) {
		const auto [hz, workUs, jitterUs] = loads[which];
		rig::Window mean;
		const int places = 4;
		for(int place = 0; place < places; place++)
		{
			rig::Case stream;
			stream.arrivals = rig::Stream(59.94, 24.0, jitterUs, 7);
			stream.work = Work(workUs);
			stream.display = DisplayAt(hz, place * 2, places * 2);
			const rig::Window seen = rig::Look(stream, rig::Play(stream), 8.0e6, 24.0e6);
			mean.delayMs += seen.delayMs / places;
			mean.perSecond += seen.perSecond / places;
			mean.uneven = std::max(mean.uneven, seen.uneven);
			mean.waitedMs = std::max(mean.waitedMs, seen.waitedMs);
			mean.lost += seen.lost;
		}
		// (the work, what nineteen pictures in twenty need of the irregularity, seen from
		// the middle of it, and a refresh, half of one of them the wait for its limit)
		const double most = (workUs + jitterUs * 0.5 + 1.0e6 / hz * 0.85) / 1000.0 + 1.6;
		const std::string what = Name("%.0f Hz, %.1f ms of work, up to %.1f ms late", hz, workUs / 1000.0, jitterUs / 1000.0);
		Check(mean.delayMs < most, "display: the program's own lateness held against the stream: " + what + ": " + rig::Tell(mean));
		Check(mean.uneven < 0.03, "display: uneven: " + what + ": " + rig::Tell(mean));
		Check(mean.lost <= (hz < 61.0 ? 4 : 0), "display: pictures given up: " + what + ": " + rig::Tell(mean));
		return jitterUs > 5000.0 ? Line(what, rig::Tell(mean) + Name(" (at most %.1f)", most)) : std::string();
	});
}

/// A network that holds the pictures up for a moment: they come at once afterwards. What it costs
/// has to be over within a second or so, on any display.
void CheckHoldUps()
{
	std::vector<std::pair<double, double>> cases;
	for(const double hz : { 240.0, 144.0, 75.0, 60.0, 59.94 })
	{
		for(const double lengthUs : { 40000.0, 80000.0, 130000.0, 250000.0, 400000.0 })
			cases.emplace_back(hz, lengthUs);
	}
	Each(cases.size(), [&cases](size_t which) {
		const auto [hz, lengthUs] = cases[which];
		const int runs = 12;
		const double windows[][2] = { { 0.0, 1.0 }, { 1.0, 2.0 }, { 2.0, 3.0 }, { 3.0, 5.0 }, { 5.0, 10.0 } };
		double more[5] = {}, limit = 0.0;
		for(int k = 0; k < runs; k++)
		{
			const double at = 50000.0 + (8.0 + 0.0137 * k) * 1.0e6;
			rig::Case held, calm;
			held.arrivals = rig::Stream(59.94, 20.0, 1500.0, 300 + static_cast<uint64_t>(k), { { at, lengthUs } });
			calm.arrivals = rig::Stream(59.94, 20.0, 1500.0, 300 + static_cast<uint64_t>(k));
			held.work = calm.work = Work(4000.0);
			held.display = calm.display = DisplayAt(hz, k, runs);
			const rig::Run a = rig::Play(held), b = rig::Play(calm);
			for(int w = 0; w < 5; w++)
			{
				const double from = at + lengthUs + windows[w][0] * 1.0e6, to = at + lengthUs + windows[w][1] * 1.0e6;
				const rig::Window seen = rig::Look(held, a, from, to);
				more[w] += (seen.delayMs - rig::Look(calm, b, from, to).delayMs) / runs;
				limit = std::max(limit, seen.guardUs);
			}
		}
		const std::string what = Name("%.2f Hz, a hold-up of %.0f ms", hz, lengthUs / 1000.0);
		const std::string came = Name("%+.2f ms in the second second, %+.2f in the third, %+.2f until the fifth", more[1], more[2], more[3]);
		Check(more[1] < 0.4 && more[2] < 0.4 && more[3] < 0.4 && more[4] < 0.3, "display: a hold-up leaves a delay behind: " + what + ": " + came + Name(", %+.2f until the tenth", more[4]));
		Check(limit < 700.0, "display: pictures that waited behind others moved the limit before a refresh: " + what + Name(": %.0f us", limit));
		return Line(what, came);
	});
	// ---- what an irregular moment had asked for is over with it: after a pause, a stream that is
	// regular again waits for no more than it needs
	{
		rig::Window after;
		for(int place = 0; place < 8; place++)
		{
			rig::Case stream;
			rig::Chance chance(60 + static_cast<uint64_t>(place));
			for(int i = 0; i < 1200; i++)
			{
				const double sent = 50000.0 + i * 1.0e6 / 59.94;
				if(sent < 10.0e6 || sent > 10.2e6)
					stream.arrivals.push_back(sent + (sent < 10.0e6 ? 8000.0 : 500.0) * chance.Next());
			}
			stream.work = Work(3000.0);
			stream.display = DisplayAt(240.0, place * 2, 16);
			after.delayMs += rig::Look(stream, rig::Play(stream), 10.4e6, 11.2e6).delayMs / 8.0;
		}
		std::printf("%s", Line("240 Hz, regular again after a pause", Name("%.2f ms from arrival to screen at once", after.delayMs)).c_str());
		Check(after.delayMs < 7.2, "display: an irregular moment still costs once it is over: " + std::to_string(after.delayMs) + " ms");
	}
	// ---- a stream that begins with several pictures at once: the next ones do not wait for it
	for(const double hz : { 240.0, 60.0 })
	{
		double more[3] = {};
		for(int place = 0; place < 8; place++)
		{
			rig::Case bunch, calm;
			for(int i = 0; i < 900; i++)
			{
				calm.arrivals.push_back(150000.0 + i * 1.0e6 / 59.94);
				bunch.arrivals.push_back(std::max(calm.arrivals.back(), 150000.0 + 7 * 1.0e6 / 59.94 + 30.0 * i));
			}
			bunch.work = calm.work = Work(4000.0);
			bunch.display = calm.display = DisplayAt(hz, place * 2, 16);
			const rig::Run a = rig::Play(bunch), b = rig::Play(calm);
			for(int w = 0; w < 3; w++)
			{
				const double from = 280000.0 + w * 1.0e6;
				more[w] += (rig::Look(bunch, a, from, from + 1.0e6).delayMs - rig::Look(calm, b, from, from + 1.0e6).delayMs) / 8.0;
			}
		}
		const std::string came = Name("%+.2f ms in the first second, %+.2f in the second, %+.2f in the third", more[0], more[1], more[2]);
		std::printf("%s", Line(Name("%.0f Hz, begins with eight pictures at once", hz), came).c_str());
		Check(more[0] < (hz > 100.0 ? 1.0 : 11.0) && more[1] < 0.8 && more[2] < 0.5, "display: a stream that begins with a bunch of pictures: " + came);
	}
	// ---- one after the other, on the displays where the pictures pile up
	cases.clear();
	for(const double hz : { 60.0, 59.94 })
	{
		for(const double everyUs : { 1.5e6, 6.0e6, 20.0e6 })
			cases.emplace_back(hz, everyUs);
	}
	Each(cases.size(), [&cases](size_t which) {
		const auto [hz, everyUs] = cases[which];
		rig::Window held, calm;
		const int runs = 6;
		for(int k = 0; k < runs; k++)
		{
			std::vector<rig::HoldUp> holdUps;
			for(double at = 3.0e6; at < 88.0e6; at += everyUs)
				holdUps.push_back({ at, 100000.0 });
			rig::Case stream;
			stream.work = Work(4000.0);
			stream.display = DisplayAt(hz, k, runs);
			stream.arrivals = rig::Stream(59.94, 90.0, 1500.0, 500 + static_cast<uint64_t>(k), holdUps);
			held.delayMs += rig::Look(stream, rig::Play(stream), 60.0e6, 88.0e6).delayMs / runs;
			stream.arrivals = rig::Stream(59.94, 90.0, 1500.0, 500 + static_cast<uint64_t>(k));
			calm.delayMs += rig::Look(stream, rig::Play(stream), 60.0e6, 88.0e6).delayMs / runs;
		}
		const std::string what = Name("%.2f Hz, 100 ms held up every %.1f s", hz, everyUs / 1.0e6);
		const std::string came = Name("%.2f ms from arrival to screen after a minute of it, %.2f without", held.delayMs, calm.delayMs);
		Check(held.delayMs < calm.delayMs + 1.0 + 8.0e6 / everyUs, "display: hold-ups that follow each other end in a delay that stays: " + what + ": " + came);
		return Line(what, came);
	});
	// ---- whatever comes: displays, streams, work, irregularity, hold-ups and hitches at random. The
	// troubles are over after 25 seconds, and the last ones must be as without any.
	{
		const size_t count = 160;
		std::vector<double> extra(count);
		Each(count, [&extra](size_t which) {
			const uint64_t seed = which + 1;
			rig::Chance chance(seed * 977 + 13);
			const auto one = [&chance](std::initializer_list<double> list) { return list.begin()[static_cast<size_t>(chance.Next() * static_cast<double>(list.size()))]; };
			const double hz = one({ 59.9, 59.94, 59.95, 60.0, 60.03, 60.0, 75.0, 120.0, 144.0, 165.0, 240.0, 239.76 }), workUs = 800.0 + 13000.0 * chance.Next() * chance.Next(), jitterUs = 200.0 + 9000.0 * chance.Next() * chance.Next();
			std::vector<rig::HoldUp> holdUps;
			for(int i = 1 + static_cast<int>(chance.Next() * 9); i > 0; i--)
				holdUps.push_back({ 1.0e6 + 23.0e6 * chance.Next(), 20000.0 + 380000.0 * chance.Next() * chance.Next() });
			std::vector<std::pair<int, double>> hitches;
			for(int i = static_cast<int>(chance.Next() * 6); i > 0; i--)
				hitches.emplace_back(static_cast<int>(60.0 * (1.0 + 23.0 * chance.Next())), 18000.0 + 130000.0 * chance.Next() * chance.Next());
			rig::Case stream;
			stream.display = DisplayAt(hz, static_cast<int>(chance.Next() * 16), 16);
			stream.pacing = chance.Next() < 0.7 ? "auto" : "smooth";
			stream.arrivals = rig::Stream(59.94, 36.0, jitterUs, seed);
			stream.work = Work(workUs);
			const rig::Window calm = rig::Look(stream, rig::Play(stream), 28.0e6, 36.0e6);
			stream.arrivals = rig::Stream(59.94, 36.0, jitterUs, seed, holdUps);
			stream.work = [work = Work(workUs), hitches](int i, double at) {
				for(const auto &[index, takes] : hitches)
				{
					if(index == i)
						return takes;
				}
				return work(i, at);
			};
			const rig::Window troubled = rig::Look(stream, rig::Play(stream), 28.0e6, 36.0e6);
			extra[which] = troubled.delayMs - calm.delayMs;
			return std::string();
		});
		const auto worst = std::max_element(extra.begin(), extra.end());
		double more = 0.0;
		for(const double one : extra)
			more += one / static_cast<double>(count);
		const std::string came = Name("once over, %+.3f ms on average, %+.2f at worst (stream %.0f)", more, *worst, static_cast<double>(worst - extra.begin()) + 1.0);
		std::printf("%s", Line(Name("%.0f streams with random troubles", static_cast<double>(count)), came).c_str());
		Check(more < 0.15 && *worst < 6.0, "display: troubles leave a delay behind: " + came);
	}
}

/// A display that is about as fast as the stream (what most of them are), one that is slower, a
/// graphics card that cannot keep up: pictures wait one behind the other, in front of the display
/// or of the thread, and the delay stays for good unless something is done about it.
void CheckPilingUp()
{
	const auto played = [](double hz, double workUs, double jitterUs, const std::vector<rig::HoldUp> &holdUps, bool rule = true, const std::function<bool(double)> &losesSignal = {}) {
		rig::Window mean;
		const int places = 4;
		for(int place = 0; place < places; place++)
		{
			rig::Case stream;
			stream.arrivals = rig::Stream(59.94, 40.0, jitterUs, 21, holdUps);
			stream.work = Work(workUs);
			stream.display = DisplayAt(hz, place * 2, places * 2);
			stream.rule = rule;
			stream.losesSignal = losesSignal;
			const rig::Window seen = rig::Look(stream, rig::Play(stream), 10.0e6, 40.0e6);
			mean.delayMs += seen.delayMs / places;
			mean.perSecond += seen.perSecond / places;
			mean.waitedMs += seen.waitedMs / places;
			mean.uneven = std::max(mean.uneven, seen.uneven);
			mean.lost = std::max(mean.lost, seen.lost);
		}
		return mean;
	};
	// ---- displays about as fast as the stream, and a hold-up long ago
	double without = 0.0;
	for(const double hz : { 60.0, 59.95, 59.94, 59.9, 59.8, 59.1 })
	{
		const std::vector<rig::HoldUp> once{ { 6.0e6, 100000.0 } };
		const rig::Window seen = played(hz, 3000.0, 1500.0, once);
		without = std::max(without, played(hz, 3000.0, 1500.0, once, false).delayMs);
		const std::string what = Name("%.2f Hz, held up for 100 ms long ago", hz);
		std::printf("  %-44s %s\n", what.c_str(), rig::Tell(seen).c_str());
		// (the work, the irregularity, half a refresh to wait on average, a whole one at most)
		Check(seen.delayMs < 21.5, "display: pictures pile up: " + what + ": " + rig::Tell(seen));
		// (what the display cannot show in thirty seconds, and one or two more)
		Check(seen.lost <= static_cast<int>(std::max(0.0, 59.94 - hz) * 30.0) + 3, "display: pictures given up for nothing: " + what + ": " + rig::Tell(seen));
	}
	Check(without > 40.0, "display: nothing piles up without the rule either: the test shows nothing (" + std::to_string(without) + " ms)");
	// ---- one at the stream's very rate: the phase between the two never moves, and where a late
	// picture now and then has no refresh left, that lasts as long as the stream
	{
		const size_t places = 16;
		std::vector<rig::Window> seen(places);
		Each(places, [&seen](size_t place) {
			rig::Case stream;
			rig::Chance chance(4004);
			double last = 0.0;
			for(int i = 0; i < 2400; i++)
			{
				last = std::max(last + 30.0, 50000.0 + i * 1.0e6 / 59.94 - 2000.0 * std::log(1.0 - chance.Next())); // (2 ms late on average, some far more)
				stream.arrivals.push_back(last);
			}
			stream.work = Work(4000.0);
			stream.display = DisplayAt(59.94, static_cast<int>(place), 16);
			stream.display.depth = 0;
			seen[place] = rig::Look(stream, rig::Play(stream), 8.0e6, 39.0e6);
			return std::string();
		});
		double delayMs = 0.0, lost = 0.0;
		for(const rig::Window &one : seen)
		{
			delayMs += one.delayMs / static_cast<double>(places);
			lost += one.lost / 31.0 / static_cast<double>(places);
		}
		const std::string came = Name("%.2f ms from arrival to screen, %.2f pictures a second never shown, over every phase", delayMs, lost);
		std::printf("%s", Line("59.94 Hz, 2 ms late, some far more", came).c_str());
		Check(delayMs < 21.0 && lost < 0.21, "display: at the stream's very rate: " + came);
	}
	// ---- slower ones: the newest picture each time the display has room for one
	for(const double hz : { 50.0, 30.0, 24.0 })
	{
		const rig::Window seen = played(hz, 3000.0, 1500.0, { { 20.0e6, 100000.0 } });
		const std::string what = Name("%.0f Hz", hz);
		std::printf("  %-44s %s\n", what.c_str(), rig::Tell(seen).c_str());
		Check(seen.delayMs < 1000.0 / hz + 8.4 + 1.5 && seen.perSecond > hz * 0.985 && seen.uneven < 0.01, "display: slower than the stream: " + what + ": " + rig::Tell(seen));
	}
	// ---- a card that has a lot to do, or too much
	struct Load
	{
		double hz, workUs, jitterUs;
	};
	std::vector<Load> loads;
	for(const double hz : { 240.0, 144.0, 60.0 })
	{
		for(const double workUs : { 12500.0, 14000.0, 15500.0, 20000.0, 24000.0 })
		{
			for(const double jitterUs : { 500.0, 9000.0 })
				loads.push_back({ hz, workUs, jitterUs });
		}
	}
	Each(loads.size(), [&](size_t which) {
		const auto [hz, workUs, jitterUs] = loads[which];
		const rig::Window seen = played(hz, workUs, jitterUs, {});
		const bool fits = workUs < 16000.0;
		const std::string what = Name("%.0f Hz, %.1f ms of work, up to %.1f ms late", hz, workUs / 1000.0, jitterUs / 1000.0);
		Check(seen.uneven < 0.03, "display: uneven when the card has a lot to do: " + what + ": " + rig::Tell(seen));
		Check(seen.delayMs < (workUs + (fits ? jitterUs * 0.6 : 8350.0) + 1.0e6 / hz * 0.7) / 1000.0 + 1.8, "display: too late when the card has a lot to do: " + what + ": " + rig::Tell(seen));
		Check(seen.lost <= (fits ? hz < 61.0 ? 12 : 0 : 560), "display: pictures lost when the card has a lot to do: " + what + ": " + rig::Tell(seen));
		return Line(what, rig::Tell(seen));
	});
	// ---- a display that does not always give its room back, or never
	{
		double last = 0.0;
		const rig::Window some = played(60.0, 4000.0, 1500.0, {}, true, [&last](double at) {
			if(at < last)
				last = 0.0; // (another run)
			if(at - last < 5.0e6)
				return false;
			last = at;
			return true;
		});
		const rig::Window none = played(60.0, 4000.0, 1500.0, {}, true, [](double) { return true; });
		std::printf("  a display that forgets to tell of its room: %s\n  one that never tells: %s\n", rig::Tell(some).c_str(), rig::Tell(none).c_str());
		Check(some.lost <= 8 && some.delayMs < 26.0, "display: a room that is not told of: " + rig::Tell(some));
		Check(none.lost <= 8 && none.delayMs < 26.0, "display: a room that is never told of: " + rig::Tell(none));
	}
	// ---- a first picture that takes long (models to load) does not make the card too slow
	{
		DisplayPacer pacer;
		DisplayPacer::Clock clock;
		int seen = 0;
		double at = 1.0e6;
		for(int i = 0; i < 40; i++, at += 16683.0)
		{
			const double workUs = i == 0 ? 84000.0 : 6000.0;
			pacer.Schedule(static_cast<int64_t>(at + workUs), 16683.0, clock, 12500.0, static_cast<int64_t>(at + 21000.0), 0.0, workUs);
			seen += pacer.Overloaded() ? 1 : 0;
		}
		Check(seen <= 20, "display: a first picture that took long has the card taken for too slow for " + std::to_string(seen) + " pictures");
	}
	// ---- a desktop in disorder for a few seconds, which misses half its refreshes: what has piled
	// up by then does not stay
	{
		rig::Window mean;
		for(int place = 0; place < 8; place++)
		{
			rig::Case stream;
			stream.arrivals = rig::Stream(59.94, 48.0, 1500.0, 90 + static_cast<uint64_t>(place));
			stream.work = Work(4000.0);
			stream.display = DisplayAt(59.94, place * 2, 16);
			stream.missed = [place](size_t refresh, double at) { return at > 10.0e6 && at < 13.0e6 && rig::Chance(refresh * 31 + static_cast<uint64_t>(place)).Next() < 0.5; };
			mean.delayMs += rig::Look(stream, rig::Play(stream), 36.0e6, 48.0e6).delayMs / 8.0;
			stream.missed = {};
			mean.waitedMs += rig::Look(stream, rig::Play(stream), 36.0e6, 48.0e6).delayMs / 8.0;
		}
		const std::string came = Name("%.2f ms from arrival to screen half a minute later, %.2f without", mean.delayMs, mean.waitedMs);
		std::printf("%s", Line("59.94 Hz, a desktop in disorder for 3 s", came).c_str());
		Check(mean.delayMs < mean.waitedMs + 2.0, "display: a moment of disorder on the desktop leaves a delay behind: " + came);
	}
	// ---- a display Windows says nothing of (a remote desktop, a virtual display). At the stream's
	// very rate a refresh more may stay; not two.
	for(const double hz : { 60.0, 59.94 })
	{
		rig::Window mean;
		for(int place = 0; place < 8; place++)
		{
			rig::Case stream;
			stream.arrivals = rig::Stream(59.94, 40.0, 1500.0, 110 + static_cast<uint64_t>(place), { { 12.0e6, 100000.0 }, { 20.0e6, 60000.0 } });
			stream.work = Work(4000.0);
			stream.display = DisplayAt(hz, place * 2, 16);
			stream.clockFrom = 1.0e12;
			const rig::Window seen = rig::Look(stream, rig::Play(stream), 25.0e6, 40.0e6);
			mean.delayMs += seen.delayMs / 8.0;
			mean.lost += seen.lost;
		}
		const std::string came = Name("%.2f ms from arrival to screen after two hold-ups, %.1f never shown in fifteen seconds", mean.delayMs, mean.lost / 8.0);
		std::printf("%s", Line(Name("%.2f Hz, no telling of the refreshes", hz), came).c_str());
		Check(mean.delayMs < (hz > 59.97 ? 18.0 : 27.0) && mean.lost <= 24, "display: Windows says nothing of its refreshes: " + came);
	}
	// ---- a console that sends fewer pictures than it was asked for, from the first one on
	for(const double fps : { 30.0, 20.0 })
	{
		rig::Window first, later;
		for(int place = 0; place < 6; place++)
		{
			rig::Case stream;
			stream.arrivals = rig::Stream(fps, 24.0, 12000.0, 70 + static_cast<uint64_t>(place));
			stream.work = Work(4000.0);
			stream.display = DisplayAt(240.0, place * 2, 12);
			const rig::Run run = rig::Play(stream);
			const rig::Window a = rig::Look(stream, run, 2.0e6, 9.0e6), b = rig::Look(stream, run, 14.0e6, 24.0e6);
			first.delayMs += a.delayMs / 6.0;
			first.uneven += a.uneven / 6.0;
			later.delayMs += b.delayMs / 6.0;
			later.uneven += b.uneven / 6.0;
		}
		const std::string came = Name("%.2f ms and ", first.delayMs) + Name("%.1f %% uneven in the first seconds, %.2f ms and %.1f %% later", 100.0 * first.uneven, later.delayMs, 100.0 * later.uneven);
		std::printf("%s", Line(Name("60 asked for, %.0f sent, 12 ms late", fps), came).c_str());
		Check(first.delayMs < later.delayMs + 2.5 && first.uneven < later.uneven + 0.04, "display: a stream slower than asked for: " + came);
	}
	// ---- the rule by itself
	{
		psr::Backlog backlog;
		DisplayPacer::Clock clock;
		clock.periodUs = 16667.0;
		clock.valid = true;
		double at = 1.0e6 + 3000.0;
		const auto turn = [&](int inFront) {
			at += 16667.0;
			return backlog.GiveUp(inFront, at, clock);
		};
		int given = 0;
		for(int i = 0; i < 10000; i++)
			given += turn(0) || turn(i % 7 < 5 ? 1 : 0) ? 1 : 0;
		Check(given == 0, "display: pictures given up although the display takes them");
		// (as many as seven wait, and the display takes one at each refresh)
		int inFront = 7, turns = 0;
		for(; inFront > 0 && turns < 100; turns++)
		{
			if(turn(inFront))
				inFront--;
		}
		Check(inFront == 0 && turns <= 6 + 6 * 3 && backlog.Count() == 7, "display: seven pictures that wait are not given up one after the other");
		// (one that says it has no room, whatever happens)
		turn(0);
		for(int i = 0; i < 60; i++)
			given += turn(1) ? 1 : 0;
		Check(given == 3, "display: a display that never tells of its room: " + std::to_string(given) + " pictures given up in a second");
		for(int i = 0; i < 60 * 3600; i++)
			given += turn(1) ? 1 : 0;
		Check(given <= 30, "display: a display that never tells of its room: " + std::to_string(given) + " pictures given up in an hour");
		turn(0);
		for(int i = 0; i < 5; i++)
			Check(!turn(1), "display: a picture given up too soon");
		Check(backlog.Near() && turn(1), "display: a picture not given up when others wait again");
		Check(!turn(0) && !backlog.Near(), "display: a picture given up when none waits any more");
		// (without the display's clock, no telling whether it helps: a few, then no more for a while)
		clock.valid = false;
		given = 0;
		for(int i = 0; i < 600; i++)
			given += turn(1) ? 1 : 0;
		Check(given == 3, "display: without the display's clock: " + std::to_string(given) + " pictures given up in ten seconds");
	}
	// ---- too slow or not: told from the stream's own rate, whatever its last pictures did
	{
		DisplayPacer pacer;
		Random random;
		const auto slow = [&](double hz, double measuredUs) { return pacer.TooSlow(1.0e6 / hz, pacer.Steady(measuredUs, 1.0e6 / 60.0)); };
		int wrong = 0;
		// (a stream that begins with a bunch of pictures, then goes on, each measure two and a half
		// in a hundred off at most: what pictures up to 12 ms late do to it)
		for(int i = 0; i < 25; i++) // (two pictures each)
			wrong += slow(60.0, 4000.0) || !slow(50.0, 4000.0) ? 1 : 0;
		pacer.Reset();
		for(int i = 0; i < 20000; i++)
		{
			// (hold-ups: one of half a second in thirty, then three in a row)
			const bool heldUp = i % 1800 >= 1760 || i % 5400 < 120;
			wrong += slow(60.0, heldUp ? 4000.0 + 300.0 * (i % 40) : 16683.0 * (0.975 + 0.05 * random.Next())) ? 1 : 0;
		}
		Check(wrong == 0, "display: 60 Hz taken for too slow, " + std::to_string(wrong) + " time(s)");
		Check(slow(50.0, 16683.0), "display: moved to a display at 50 Hz, not seen");
		Check(slow(50.0, 16683.0 * 0.95) && slow(30.0, 16683.0) && pacer.TooSlow(0.0, 16683.0), "display: 50 or 30 Hz taken for fast enough");
		pacer.Restart();
		Check(slow(50.0, 16683.0), "display: a new start forgets that the display is slow");
		Check(!slow(60.0, 16683.0) && !slow(59.1, 16683.0), "display: moved back to one at 60 Hz, not seen");
		// (a console that sends 30, or 20, whatever it was asked for: 30 Hz are enough)
		for(int i = 0; i < 130; i++)
			slow(30.0, 33367.0);
		Check(!slow(30.0, 33367.0), "display: 30 Hz too slow for 30 pictures per second");
		pacer.Reset();
		const double asked = 1.0e6 / 60.0;
		Check(pacer.Steady(0.0, asked) == asked && pacer.Steady(50000.0, asked) == 50000.0 && pacer.Steady(0.0, asked) == 50000.0 && pacer.Steady(5000.0, asked) == asked,
				"display: a stream that begins at 20 per second, or with a bunch, is not taken for what it is");
	}
	// ---- from one display to another, on the way
	{
		rig::Case stream;
		stream.arrivals = rig::Stream(59.94, 70.0, 1500.0, 33, { { 21.0e6, 90000.0 }, { 47.0e6, 150000.0 } });
		stream.work = Work(4000.0);
		stream.display.parts = { { 0.0, 240.0 }, { 10.0e6, 60.0 }, { 25.0e6, 50.0 }, { 35.0e6, 144.0 }, { 45.0e6, 59.94 }, { 60.0e6, 240.0 } };
		const rig::Run run = rig::Play(stream);
		for(size_t i = 0; i < stream.display.parts.size(); i++)
		{
			const auto &part = stream.display.parts[i];
			const double until = i + 1 < stream.display.parts.size() ? stream.display.parts[i + 1].fromUs : 70.0e6;
			const rig::Window seen = rig::Look(stream, run, part.fromUs + 4.0e6, until - 0.2e6);
			const std::string what = Name("moved to %.2f Hz", part.hz);
			std::printf("  %-44s %s\n", what.c_str(), rig::Tell(seen).c_str());
			Check(seen.delayMs < 4.0 + 1000.0 / part.hz * (part.hz > 59.0 ? 2.1 : 2.5) + 1.5 && seen.perSecond > std::min(part.hz, 59.94) * 0.985, "display: from one display to another: " + what + ": " + rig::Tell(seen));
		}
	}
	// ---- how the pictures come
	{
		using Use = psr::ArrivalPace::Use;
		const auto feed = [](const std::vector<double> &arrivals, Use use, const std::function<void(const psr::ArrivalPace &, const psr::ArrivalPace::Turn &, int64_t)> &each) {
			psr::ArrivalPace pace;
			for(const double at : arrivals)
			{
				const auto turn = pace.Came(static_cast<int64_t>(at), use);
				each(pace, turn, static_cast<int64_t>(at));
			}
		};
		// (regular enough, or held up now and then: each picture is worked on when it comes)
		bool early = true;
		size_t most = 0;
		for(const double lengthUs : { 60000.0, 80000.0, 95000.0, 300000.0 })
		{
			feed(rig::Stream(59.94, 20.0, 3000.0, 3, { { 6.0e6, lengthUs }, { 12.0e6, lengthUs } }), Use::Even, [&](const psr::ArrivalPace &, const psr::ArrivalPace::Turn &turn, int64_t at) {
				early = early && turn.dueUs == at;
				most = std::max(most, turn.most);
			});
		}
		Check(early && most == 2, "arrivals: a hold-up that comes alone has the next pictures wait");
		// (very irregular: turns that follow each other evenly, and more pictures may wait)
		double last = 0.0, steps = 0.0;
		int count = 0;
		most = 0;
		feed(rig::Stream(59.94, 20.0, 26000.0, 4), Use::Even, [&](const psr::ArrivalPace &pace, const psr::ArrivalPace::Turn &turn, int64_t at) {
			Check(turn.dueUs >= at, "arrivals: a turn before the picture is there");
			if(at > 5000000)
			{
				steps += std::fabs(static_cast<double>(turn.dueUs) - last - pace.IntervalUs());
				count++;
				most = std::max(most, turn.most);
			}
			last = static_cast<double>(turn.dueUs);
		});
		Check(count > 0 && steps / count < 4000.0 && most == 4, "arrivals: turns on a very irregular link are " + std::to_string(steps / std::max(1, count) / 1000.0) + " ms off each other");
		// (what each use lets wait)
		feed(rig::Stream(59.94, 4.0, 26000.0, 4), Use::Newest, [&](const psr::ArrivalPace &, const psr::ArrivalPace::Turn &turn, int64_t at) { Check(turn.most == 1 && turn.dueUs == at, "arrivals: only the newest was asked for"); });
		feed(rig::Stream(59.94, 4.0, 26000.0, 4), Use::Generated, [&](const psr::ArrivalPace &, const psr::ArrivalPace::Turn &turn, int64_t at) { Check(turn.most == 4 && turn.dueUs == at, "arrivals: with frame generation nothing waits for its turn"); });
	}
}

void CheckDisplayPacing()
{
	// The longest a picture may be kept back with the limits where they start: the
	// room allowed, twice (as far before the others as the latest one accepted is
	// after them), what is kept above it, the two limits and the stretch before a
	// limit in which a refresh given up is not taken back (three tenths of the
	// room); and the timer's lateness. (With a regular stream, whose room is its own
	// half millisecond: 500 + 50 + 600 + 500 + 150 + 300.)
	const auto holdLimit = [](double capUs) { return 2.0 * capUs + 50.0 + 600.0 + 500.0 + std::clamp(0.3 * capUs, 150.0, 1000.0) + 300.0; };

	// ---- a console's stream (59.94 pictures per second) on a 240 Hz display: four
	// refreshes a picture, five for one picture in 250 (the stream is a hair slower
	// than a quarter of the display). As soon as ready, the pictures that are done
	// around a refresh's limit go to either side of it.
	{
		const Screen screen;
		Stream stream;
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a console's stream at 240 Hz", plain, paced);
		Check(plain.usual == 4 && paced.usual == 4, "display: four refreshes a picture expected at 240 Hz");
		Check(plain.UnevenShare() > 0.04, "display: the test stream should be uneven when shown as soon as ready (" + Share(plain) + ")");
		Check(paced.UnevenShare() < 0.012, "display: too many uneven pictures in step with the display (" + Share(paced) + ")");
		Check(paced.hitches == 0, "display: a hitch in step with the display");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: in step costs too much delay (" + Share(paced) + " against " + Share(plain) + ")");
		// (a regular stream: the room is its own half millisecond, not what was allowed)
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture of a regular stream kept back for long (" + Share(paced) + ")");
		Check(pacer.GetFigures().anew == 0 && pacer.GetFigures().guardUs == 600.0 && pacer.GetFigures().afterUs == 500.0,
				"display: a regular stream on a quiet desktop moved something (" + Limits(pacer) + ")");
	}
	// ---- the other way: a stream a hair faster than a quarter of the display
	{
		const Screen screen;
		Stream stream;
		stream.fps = 60.03;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true);
		Tell("a stream faster than the display", plain, paced);
		Check(plain.UnevenShare() > 0.02, "display: the faster test stream should be uneven as soon as ready (" + Share(plain) + ")");
		Check(paced.UnevenShare() < 0.012, "display: too many uneven pictures with a stream faster than the display (" + Share(paced) + ")");
		// (such a stream passes each refresh's limit towards the earlier refresh: the
		// stretch before a limit in which that refresh is not taken yet is delay for it)
		Check(paced.delayUs - plain.delayUs < 600.0, "display: in step costs too much delay with a faster stream (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- a less regular stream
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 1500.0;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true);
		Tell("an irregular stream (1.5 ms)", plain, paced);
		Check(plain.UnevenShare() > 0.10, "display: an irregular stream should be very uneven as soon as ready (" + Share(plain) + ")");
		Check(paced.UnevenShare() < 0.03, "display: too many uneven pictures with an irregular stream (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 1800.0, "display: in step costs too much delay with an irregular stream (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.longestHoldUs < 1500.0 + 1600.0, "display: a picture of an irregular stream kept back for long (" + Share(paced) + ")");
	}
	// ---- a stream more irregular than the room allowed for it (a poor wireless
	// link: pictures up to 6 ms late, more than a refresh): the late ones go to the
	// first refresh they are in time for, the others are not kept back beyond what
	// was allowed, the line is drawn through all of them and not anew every other
	// second, and nothing gets worse than without the pacer
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 6000;
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a very irregular stream (6 ms)", plain, paced);
		Check(paced.longestHoldUs < holdLimit(2000.0), "display: a picture of a very irregular stream kept back too long (" + Share(paced) + ")");
		Check(paced.UnevenShare() < plain.UnevenShare(), "display: a very irregular stream made worse (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.delayUs - plain.delayUs < 2000.0, "display: a very irregular stream delayed too much (" + Share(paced) + " against " + Share(plain) + ")");
		Check(!pacer.Off(), "display: given up on a stream that is only irregular");
		Check(pacer.GetFigures().anew <= 1, "display: the rhythm of an irregular stream taken anew again and again (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().guardUs == 600.0, "display: an irregular stream moved the limit (" + Limits(pacer) + ")");
	}
	// ---- the same with more room allowed (the pacing made for smoothness): it is used
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 6000;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 8300.0);
		Tell("...with room for it (8.3 ms)", plain, paced);
		// (a line drawn through pictures this irregular is itself a little unsteady:
		// near a refresh's limit it must not pass from one side to the other and back)
		Check(paced.UnevenShare() < 0.022, "display: room allowed for an irregular stream not used, or a refresh taken back and given up again (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.longestHoldUs < 6000.0 + 1700.0, "display: a picture kept back beyond the stream's own irregularity (" + Share(paced) + ")");
	}
	// ---- on such a link, a picture that comes well before the others (one in
	// twenty, up to 4 ms before the earliest of them) is not kept back until its
	// place: that would be more than twice the room allowed
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 6000;
		stream.trouble = [](int i) { return Chance(i, 1) < 0.05 ? 0.0 : 4000.0; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(paced.longestHoldUs < holdLimit(2000.0), "display: a picture that came early kept back beyond the room allowed (" + Share(paced) + ")");
		Check(pacer.GetFigures().anew <= 1, "display: pictures that come early had the rhythm taken anew (" + Limits(pacer) + ")");
	}
	// ---- a perfectly regular stream costs next to nothing
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 0.0;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true);
		Tell("a perfectly regular stream", plain, paced);
		Check(paced.UnevenShare() < 0.008, "display: uneven pictures with a regular stream (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 400.0, "display: in step costs delay with a regular stream (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- a display the stream does not divide: 60 pictures per second at 144 Hz is
	// 2.4 refreshes a picture, so two and three refreshes in turn (2 2 3 2 3). The
	// best that can be done is that pattern, never two long ones in a row.
	{
		Screen screen;
		screen.periodUs = 1.0e6 / 144.0;
		Stream stream;
		stream.fps = 60.0;
		const Played paced = Play(screen, stream, true);
		int wrong = 0, twoLong = 0, longOnes = 0;
		for(size_t i = 0; i < paced.stayed.size(); i++)
		{
			if(paced.stayed[i] != 2 && paced.stayed[i] != 3)
				wrong++;
			if(paced.stayed[i] == 3)
				longOnes++;
			if(i > 0 && paced.stayed[i] == 3 && paced.stayed[i - 1] == 3)
				twoLong++;
		}
		Check(wrong == 0, "display: at 144 Hz a picture stayed neither two nor three refreshes");
		Check(twoLong <= 2, "display: at 144 Hz, two long pictures in a row " + std::to_string(twoLong) + " times");
		Check(std::abs(longOnes - paced.pictures * 2 / 5) <= 3, "display: at 144 Hz, not two long pictures in five");
	}
	// ---- a 60 Hz display: a refresh a picture
	{
		Screen screen;
		screen.periodUs = 1.0e6 / 60.0;
		Stream stream;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true);
		Tell("a console's stream at 60 Hz", plain, paced);
		Check(paced.usual == 1, "display: a refresh a picture expected at 60 Hz");
		Check(paced.UnevenShare() < 0.006, "display: too many uneven pictures at 60 Hz (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: in step costs too much delay at 60 Hz (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture kept back for long at 60 Hz (" + Share(paced) + ")");
	}
	// ---- the very first pictures, before there is a line to go by: each for the
	// first refresh it is in time for, and kept back by the two limits at most
	{
		const Screen screen;
		for(int phase = 0; phase < 40; phase++)
		{
			DisplayPacer pacer;
			for(int i = 0; i < 8; i++)
			{
				const double ready = 700000.0 + phase * screen.periodUs / 40.0 + i * 16683.0;
				const DisplayPacer::Plan plan = pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
				Check(plan.latchUs > 0.0, "display: one of the first pictures given no refresh");
				Check(static_cast<double>(plan.presentAtUs) - ready < 50.0 + 600.0 + 500.0 + 500.0 + 2.0, "display: one of the first pictures kept back for long");
				Check(plan.latchUs - ready < screen.periodUs + 50.0 + 600.0 + 500.0 + 1.0, "display: one of the first pictures given a refresh further than the next it is in time for");
				Check(static_cast<double>(plan.presentAtUs) <= plan.latchUs - 600.0 && static_cast<double>(plan.presentAtUs) >= plan.latchUs - screen.periodUs + 500.0,
						"display: one of the first pictures handed over outside the time of its refresh");
			}
		}
	}
	// ---- the stream stops for half a second (a scene that loads), then goes on:
	// nothing of what was known holds, and the very next picture is given a refresh
	// like the first ones of a stream
	{
		const Screen screen;
		DisplayPacer pacer;
		double ready = 700000.0;
		for(int i = 0; i < 100; i++, ready += 16683.0)
			pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
		ready += 508000.0;
		const DisplayPacer::Plan plan = pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
		Check(plan.latchUs > 0.0 && !plan.late, "display: the first picture after a pause given no refresh");
		Check(static_cast<double>(plan.presentAtUs) - ready < 50.0 + 600.0 + 500.0 + 150.0 + 2.0, "display: the first picture after a pause kept back for long");
		Check(pacer.GetFigures().anew == 1, "display: a pause not taken for a new start");
	}
	// ---- pictures that never come (one in 200): each leaves one long stay, and
	// nothing else; no picture is kept back for long because of it.
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [](int i) { return i % 200 == 199 ? -1.0 : 0.0; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a picture lost in 200", Play(screen, stream, false), paced);
		const int lost = stream.count / 200;
		Check(paced.uneven <= lost + paced.pictures / 150 + 2, "display: lost pictures leave too many uneven ones (" + Share(paced) + ")");
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture kept back too long after a lost one (" + Share(paced) + ")");
		Check(pacer.GetFigures().anew == 0, "display: a lost picture had the rhythm taken anew (" + Limits(pacer) + ")");
	}
	// ---- the same on an irregular link: a picture that is a whole picture late is
	// still told from one that is only late
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 4000.0;
		stream.count = 6000;
		stream.trouble = [](int i) { return i % 200 == 199 ? -1.0 : 0.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("...on an irregular link (4 ms)", plain, paced);
		Check(paced.UnevenShare() < plain.UnevenShare(), "display: lost pictures on an irregular link made worse (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.longestHoldUs < holdLimit(2000.0), "display: a picture kept back too long after a lost one on an irregular link (" + Share(paced) + ")");
		Check(pacer.GetFigures().anew <= 1, "display: lost pictures on an irregular link had the rhythm taken anew (" + Limits(pacer) + ")");
	}
	// ---- a picture 20 ms late, the next one right behind it (a network hiccup),
	// every five seconds
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [](int i) { return i % 300 == 150 ? 20000.0 : i % 300 == 151 ? 3500.0 : 0.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a network hiccup every five seconds", plain, paced);
		Check(paced.uneven <= (stream.count / 300) * 4 + paced.pictures / 150, "display: a hiccup leaves too many uneven pictures (" + Share(paced) + ")");
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture kept back too long after a hiccup (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: hiccups delay every picture (" + Share(paced) + " against " + Share(plain) + ")");
		Check(pacer.GetFigures().guardUs == 600.0 && pacer.GetFigures().anew == 0, "display: hiccups moved something (" + Limits(pacer) + ")");
	}
	// ---- two pictures in a row 10 ms late, then the stream as before: neither a
	// picture that was lost (they are not a whole picture late) nor a rhythm that
	// changed (they are only two)
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [](int i) { return i % 300 == 150 ? 10000.0 : i % 300 == 151 ? 10300.0 : 0.0; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(pacer.GetFigures().anew == 0, "display: two late pictures had the rhythm taken anew (" + Limits(pacer) + ")");
		Check(paced.uneven <= (stream.count / 300) * 6 + paced.pictures / 80, "display: two late pictures leave too many uneven ones (" + Share(paced) + ")");
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture kept back too long after two late ones (" + Share(paced) + ")");
	}
	// ---- a link on which one picture in twelve comes 3 to 5 ms late: two of them
	// follow each other now and then, and are late alike. That is no new rhythm.
	{
		const Screen screen;
		Stream stream;
		stream.count = 6000;
		stream.trouble = [](int i) { return Chance(i, 2) < 0.08 ? 3000.0 + 2000.0 * Chance(i, 3) : 0.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("one picture in twelve 3 to 5 ms late", plain, paced);
		Check(pacer.GetFigures().anew == 0, "display: late pictures that follow each other had the rhythm taken anew (" + Limits(pacer) + ")");
		Check(paced.UnevenShare() < plain.UnevenShare(), "display: a link with late pictures made worse (" + Share(paced) + " against " + Share(plain) + ")");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: every picture pays for the late ones of the link (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- the work on a picture takes another time from one picture on (another
	// upscaler was chosen: 3 ms more, then 3 ms less): even again within half a second
	for(int way = 0; way < 2; way++)
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [way](int i) { return (i >= 1500) == (way == 0) ? 3000.0 : 0.0; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		int off = 0;
		for(size_t i = 1500 - kWarmUp + 30; i < paced.stayed.size(); i++)
			off += paced.stayed[i] != 4 ? 1 : 0;
		Check(off <= 12, "display: uneven long after the work on a picture changed (" + std::to_string(off) + " pictures, " + Limits(pacer) + ")");
		Check(pacer.GetFigures().anew == 1, "display: the line not drawn anew, once, when the work on a picture changed (" + Limits(pacer) + ")");
		Check(paced.longestHoldUs < holdLimit(2000.0), "display: a picture kept back too long when the work on a picture changed (" + Share(paced) + ")");
	}
	// ---- the stream's pictures all come 9.5 ms later from one picture on (more
	// than half a picture: not to be taken for a picture that was lost and the next
	// one early): no picture kept back for it, and even again within half a second
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [](int i) { return i >= 1500 ? 9500.0 : 0.0; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		int off = 0;
		for(size_t i = 1500 - kWarmUp + 30; i < paced.stayed.size(); i++)
			off += paced.stayed[i] != 4 ? 1 : 0;
		Check(off <= 12, "display: uneven long after the stream shifted (" + std::to_string(off) + " pictures, " + Limits(pacer) + ")");
		Check(paced.longestHoldUs < 500.0 + 1600.0, "display: a picture kept back because the stream shifted (" + Share(paced) + ")");
	}
	// ---- the stream's cadence changes for good (every other picture is no longer
	// shown: a game followed at 30 pictures per second): even again within a second
	{
		const Screen screen;
		Stream stream;
		stream.count = 6000;
		stream.trouble = [](int i) { return i >= 2000 && i % 2 == 1 ? -1.0 : 0.0; };
		const Played paced = Play(screen, stream, true);
		// (after the change: the pictures kept of the first part, and 30 more for a second)
		const size_t settled = 2000 - kWarmUp + 30;
		int off = 0, all = 0;
		for(size_t i = settled; i < paced.stayed.size(); i++, all++)
			off += paced.stayed[i] != 8 ? 1 : 0;
		Check(all > 1500, "display: the slower part of the test stream is missing");
		Check(off < all / 50, "display: uneven after the stream's cadence changed (" + std::to_string(off) + " of " + std::to_string(all) + ")");
	}
	// ---- the graphics card kept busy by something else now and then: those
	// pictures come late, the others must not pay for them
	{
		const Screen screen;
		Stream stream;
		stream.trouble = [](int i) { return i % 50 == 25 ? 1800.0 : 0.0; };
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true);
		Tell("a card kept busy one picture in 50", plain, paced);
		Check(paced.UnevenShare() < 0.025, "display: too many uneven pictures with a card busy now and then (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: every picture pays for the late ones (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- no clock: as soon as ready, as before
	{
		const Screen screen;
		Stream stream;
		stream.count = 600;
		const Played paced = Play(screen, stream, true, 2000.0, nullptr, false);
		Check(paced.longestHoldUs < 60.0, "display: pictures kept back without a clock to aim by");
	}
	// ---- a system whose limit is earlier than usual: the pictures handed over near
	// it land one refresh late, and the limit is learnt
	{
		Screen screen;
		screen.cutoffUs = 1500.0;
		Stream stream;
		stream.count = 6000;
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a limit earlier than usual (1.5 ms)", plain, paced);
		Check(pacer.GetFigures().guardUs >= 1300.0 && pacer.GetFigures().guardUs < 1900.0, "display: an earlier limit was not learnt (" + Limits(pacer) + ")");
		Check(!pacer.Off(), "display: given up on a display that only has an earlier limit");
		// (once learnt: the second half of the playback)
		Check(paced.UnevenShareFrom(paced.stayed.size() / 2) < 0.012, "display: still uneven after the limit was learnt (" + Share(paced) + ")");
	}
	// ---- a desktop busy for a while (75 seconds): Windows then settles each refresh
	// two and a half milliseconds before it instead of half a millisecond. The limit
	// follows within seconds, and is back within two minutes of quiet.
	{
		const Screen screen;
		Stream stream;
		stream.count = 1500 + 4500 + 7500;
		stream.cutoff = [](int i) { return i >= 1500 && i < 6000 ? 2500.0 : 450.0; };
		double soon = 0.0, whileBusy = 0.0, aMinuteAfter = 0.0;
		stream.watch = [&](int i, const DisplayPacer &pacer) {
			if(i == 1500 + 600)
				soon = pacer.GetFigures().guardUs;
			if(i == 5999)
				whileBusy = pacer.GetFigures().guardUs;
			if(i == 6000 + 3600)
				aMinuteAfter = pacer.GetFigures().guardUs;
		};
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("a desktop busy for a while", plain, paced);
		Check(paced.UnevenShare() < 0.02, "display: too many uneven pictures with a desktop busy for a while (" + Share(paced) + ")");
		Check(!pacer.Off(), "display: given up because the desktop was busy");
		Check(soon > 2000.0, "display: the limit did not follow a busy desktop within ten seconds (" + std::to_string(soon) + ")");
		Check(whileBusy > 2300.0 && whileBusy < 2900.0, "display: the limit is not where a busy desktop needs it (" + std::to_string(whileBusy) + ")");
		Check(aMinuteAfter < whileBusy - 700.0, "display: the limit hardly came back a minute after the desktop was quiet again (" + std::to_string(aMinuteAfter) + ")");
		Check(pacer.GetFigures().guardUs == 600.0, "display: the limit did not come back once the desktop was quiet (" + Limits(pacer) + ")");
		Check(paced.delayUs - plain.delayUs < 1500.0, "display: a desktop busy for a while costs too much delay (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- a desktop that stays busy: once the limit is learnt, taking some of it off
	// to see whether it is still needed costs next to nothing
	{
		const Screen screen;
		Stream stream;
		stream.count = 21000;
		stream.cutoff = [](int i) { return i >= 300 ? 2500.0 : 450.0; };
		uint64_t missedBefore = 0;
		stream.watch = [&](int i, const DisplayPacer &pacer) {
			if(i == 6000)
				missedBefore = pacer.GetFigures().missed;
		};
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		const uint64_t missed = pacer.GetFigures().missed - missedBefore;
		std::printf("  %-38s %d presentations shown late in the last 15000 pictures, %s\n", "a desktop that stays busy", static_cast<int>(missed), Limits(pacer).c_str());
		Check(!pacer.Off(), "display: given up because the desktop stays busy");
		Check(pacer.GetFigures().guardUs > 2300.0 && pacer.GetFigures().guardUs < 2900.0, "display: the limit is not where a desktop that stays busy needs it (" + Limits(pacer) + ")");
		Check(paced.UnevenShareFrom(3000) < 0.008, "display: a desktop that stays busy keeps costing uneven pictures (" + Share(paced) + ")");
		// (four minutes: a try every forty seconds or more, two or three presentations each)
		Check(missed <= 20, "display: seeing whether the limit is still needed costs too many pictures shown late (" + std::to_string(missed) + ")");
	}
	// ---- an irregular link and a busy desktop together: the pictures handed over
	// well into their time land now here, now there (which is not a display without
	// a clock: those handed over at the start of their time say so), and the limit
	// is learnt all the same
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 6000;
		stream.cutoff = [](int i) { return i >= 300 ? 2500.0 : 450.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up on an irregular link with a busy desktop");
		Check(pacer.GetFigures().guardUs > 2200.0 && pacer.GetFigures().guardUs < 2900.0, "display: the limit not learnt on an irregular link (" + Limits(pacer) + ")");
		Check(paced.UnevenShare() < plain.UnevenShare(), "display: an irregular link with a busy desktop made worse (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- the same with a desktop so busy that Windows settles each refresh 3.6 ms
	// before it, of the 4.2 ms a refresh lasts: next to no time is left to hand a
	// picture over, so every picture goes at the very start of it. Not given up.
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 9000;
		stream.cutoff = [](int i) { return i >= 300 ? 3600.0 : 450.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("an irregular link, a very busy desktop", plain, paced);
		Check(!pacer.Off(), "display: given up on an irregular link with a very busy desktop (" + Limits(pacer) + ")");
		// (by one limit or the other: the instant Windows settles a refresh at is then
		// 0.57 ms after the one before, which either of them can keep the pictures clear of)
		Check(pacer.GetFigures().guardUs > 3300.0 || pacer.GetFigures().afterUs >= 600.0, "display: no limit learnt with a very busy desktop (" + Limits(pacer) + ")");
		Check(paced.UnevenShareFrom(paced.stayed.size() / 2) < plain.UnevenShareFrom(plain.stayed.size() / 2) * 0.6,
				"display: an irregular link with a very busy desktop not improved (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- an irregular link and a desktop that is busy one refresh in two: the
	// pictures handed over well into their time land now here, now there for as long
	// as the limit takes to follow. Those handed over at the start of their time do
	// not: this is no display without a clock.
	{
		const Screen screen;
		Stream stream;
		stream.jitterUs = 6000.0;
		stream.count = 6000;
		stream.cutoff = [](int i) { return i >= 300 && Chance(i, 6) < 0.5 ? 3000.0 : 450.0; };
		DisplayPacer pacer;
		Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up on an irregular link with a desktop busy one refresh in two (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().guardUs > 2700.0, "display: the limit not learnt with a desktop busy one refresh in two (" + Limits(pacer) + ")");
	}
	// ---- a 120 Hz display on which Windows settles one refresh in two 7.6 ms
	// before it: further than the limit goes (6 ms), so the pictures handed
	// over between the two keep landing now on their refresh, now on the next. That
	// is not what a display without a clock looks like (the pictures handed over at
	// the start of their time land where they are meant), and it is not given up.
	{
		Screen screen;
		screen.periodUs = 1.0e6 / 120.0;
		Stream stream;
		// (a stream that drifts slowly across the refresh: ten seconds between those two limits)
		stream.fps = 59.99;
		stream.count = 4000;
		stream.cutoff = [](int i) { return Chance(i, 7) < 0.5 ? 7600.0 : 450.0; };
		DisplayPacer pacer;
		Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up because the pictures handed over late land now here, now there (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().guardUs == 6000.0, "display: the limit did not go as far as it can (" + Limits(pacer) + ")");
	}
	// ---- Windows running a refresh late for a while (a busy desktop): every picture
	// lands one refresh after the one meant, as evenly as before. Not a reason to give
	// up, nor to move a limit: no limit would have changed it.
	// (Begun at four moments of the stream's slow drift across a refresh: at some of
	// them the pictures are handed over when they are ready, at others at the start
	// of their time.)
	for(int moment = 0; moment < 4; moment++)
	{
		const Screen screen;
		Stream stream;
		stream.count = 4000;
		const int from = 1000 + moment * 60;
		stream.screenTrouble = [from](int i, Random &) { return i >= from && i < from + 1200 ? 1.0 : 0.0; };
		// (while nothing but late presentations is seen, it reads like a limit that is
		// too short; two seconds later that must be over, and undone)
		double soonAfter = 0.0;
		uint64_t elsewhere = 0;
		stream.watch = [&](int i, const DisplayPacer &pacer) {
			if(i == from + 120)
				soonAfter = pacer.GetFigures().guardUs;
			// (half a second after Windows is on time again)
			if(i == from + 1200 + 30)
				elsewhere = pacer.GetFigures().missed + pacer.GetFigures().early;
		};
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up because Windows ran late for a while");
		Check(soonAfter < 1000.0 && pacer.GetFigures().guardUs < 1000.0 && pacer.GetFigures().afterUs == 500.0,
				"display: Windows running late moved the limits (" + std::to_string(static_cast<int>(soonAfter)) + " us two seconds later, " + Limits(pacer) + ")");
		Check(pacer.GetFigures().missed + pacer.GetFigures().early <= elsewhere + 2, "display: pictures still counted as shown elsewhere than meant long after Windows ran late ("
				+ std::to_string(pacer.GetFigures().missed + pacer.GetFigures().early - elsewhere) + ")");
		Check(paced.UnevenShare() < 0.02, "display: uneven while Windows ran late (" + Share(paced) + ")");
		Check(paced.delayUs - plain.delayUs < 1000.0, "display: Windows running late for a while delays the pictures afterwards (" + Share(paced) + " against " + Share(plain) + ")");
	}
	// ---- a system on which Windows settles each refresh just after it has begun
	// (0.2 ms), and later now and then (0.8 ms, one refresh in ten): the pictures
	// handed over at the start of their time are then taken with the refresh
	// before. The limit after a refresh follows; the one before it does not move.
	{
		const Screen screen;
		Stream stream;
		stream.count = 6000;
		stream.cutoff = [](int i) { return Chance(i, 5) < 0.1 ? -800.0 : -200.0; };
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("refreshes settled after they began", plain, paced);
		Check(!pacer.Off(), "display: given up on a system that settles its refreshes after they began");
		Check(pacer.GetFigures().afterUs >= 800.0 && pacer.GetFigures().afterUs <= 1000.0, "display: the limit after a refresh was not learnt (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().guardUs == 600.0, "display: the wrong limit moved (" + Limits(pacer) + ")");
		Check(paced.UnevenShareFrom(paced.stayed.size() / 2) < 0.015, "display: still uneven after the limit after a refresh was learnt (" + Share(paced) + ")");
	}
	// ---- and one on which it always does so 0.7 ms after: wherever that instant is,
	// the pictures end up handed over on one side of it
	{
		Screen screen;
		screen.cutoffUs = -700.0;
		Stream stream;
		stream.count = 6000;
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up on a system that settles its refreshes well after they began");
		Check(paced.UnevenShareFrom(paced.stayed.size() / 2) < 0.015, "display: uneven on a system that settles its refreshes well after they began (" + Share(paced) + ", " + Limits(pacer) + ")");
	}
	// ---- a picture that goes straight to the display (no desktop composed in
	// between): on screen at the very refresh it was meant for. Another usual
	// number, learnt as such; the limits stay where they are.
	{
		Screen screen;
		screen.depth = 0;
		Stream stream;
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up on pictures that go straight to the display");
		Check(pacer.GetFigures().guardUs == 600.0 && pacer.GetFigures().afterUs == 500.0, "display: pictures going straight to the display moved the limits (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().checked > 500 && pacer.GetFigures().missed + pacer.GetFigures().early < pacer.GetFigures().checked / 50,
				"display: pictures going straight to the display counted as shown elsewhere than meant");
		Check(paced.UnevenShare() < 0.012, "display: uneven when pictures go straight to the display (" + Share(paced) + ")");
	}
	// ---- two ways to the display in turn, fifty seconds each, as Windows does on a
	// busy desktop: straight to it (on screen at the very refresh meant, taken until
	// 0.3 ms before) or composed (a refresh later, settled a millisecond and a half
	// before). Each has its own limit: what the second one needs is known at once
	// when it comes back, and costs the first one nothing meanwhile.
	{
		const Screen screen;
		Stream stream;
		stream.count = 12000;
		stream.depth = [](int i) { return (i / 3000) % 2 == 0 ? 0 : 1; };
		stream.cutoff = [](int i) { return (i / 3000) % 2 == 0 ? 300.0 : 1500.0; };
		double composed = 0.0, straight = 0.0, composedAgain = 0.0;
		stream.watch = [&](int i, const DisplayPacer &pacer) {
			if(i == 5999)
				composed = pacer.GetFigures().guardUs;
			if(i == 6000 + 90)
				straight = pacer.GetFigures().guardUs;
			if(i == 9000 + 90)
				composedAgain = pacer.GetFigures().guardUs;
		};
		DisplayPacer pacer;
		const Played plain = Play(screen, stream, false);
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Tell("two ways to the display in turn", plain, paced);
		Check(!pacer.Off(), "display: given up because the way to the display changes");
		Check(composed >= 1300.0 && composed < 1900.0, "display: the limit of composed pictures not learnt (" + std::to_string(composed) + ")");
		Check(straight == 600.0, "display: pictures that go straight to the display pay for the limit of composed ones (" + std::to_string(straight) + ")");
		Check(composedAgain >= composed - 300.0, "display: the limit of composed pictures forgotten while they went straight to the display (" + std::to_string(composedAgain) + ")");
		Check(paced.UnevenShare() < 0.012, "display: too many uneven pictures when the way to the display changes (" + Share(paced) + ")");
	}
	// ---- now and then Windows puts a few pictures in a row on screen at once,
	// wherever in a refresh that is (three every second here). Those say nothing of
	// the limits, which stay where they are; nor are they a display without a clock.
	{
		const Screen screen;
		Stream stream;
		stream.count = 6000;
		stream.atOnce = [](int i) { return i >= 300 && i % 60 < 3; };
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(!pacer.Off(), "display: given up because a few pictures were put on screen at once");
		Check(pacer.GetFigures().guardUs == 600.0 && pacer.GetFigures().afterUs == 500.0, "display: pictures put on screen at once moved the limits (" + Limits(pacer) + ")");
		Check(pacer.GetFigures().missed + pacer.GetFigures().early == 0, "display: pictures put on screen at once counted as shown elsewhere than meant");
	}
	// ---- a display that follows no clock (a variable refresh rate): aiming at
	// refreshes only delays the pictures there, and is given up
	{
		const Screen screen;
		Stream stream;
		stream.screenTrouble = [](int, Random &random) { return std::floor(random.Next() * 3.0); };
		DisplayPacer pacer;
		Play(screen, stream, true, 2000.0, &pacer);
		Check(pacer.Off(), "display: still aiming at the refreshes of a display that has none");
		Check(pacer.TakeGaveUp() && !pacer.TakeGaveUp(), "display: giving up is told once");
		// (given up: every picture as soon as ready, whatever the clock says)
		const DisplayPacer::Plan plan = pacer.Schedule(900000000, 16683.0, screen.ClockAt(900000000.0), 2000.0);
		Check(plan.presentAtUs == 900000000 && plan.latchUs == 0.0, "display: a picture kept back after the display was given up");
		// (and tried anew when the caller says so)
		pacer.Reset();
		Check(!pacer.Off() && !pacer.TakeGaveUp(), "display: still given up after starting anew");
	}
	// ---- the numbers of presentations are counted on 32 bits and wrap round: nothing
	// changes when they do
	{
		const Screen screen;
		Stream stream;
		stream.firstNumber = 0xFFFFFFFFu - 1000u;
		DisplayPacer pacer;
		const Played paced = Play(screen, stream, true, 2000.0, &pacer);
		Check(paced.UnevenShare() < 0.012 && paced.hitches == 0, "display: uneven when the presentations' numbers wrap round (" + Share(paced) + ")");
		Check(pacer.GetFigures().checked > 1500 && pacer.GetFigures().missed + pacer.GetFigures().early == 0,
				"display: presentations no longer checked once their numbers wrapped round (" + std::to_string(pacer.GetFigures().checked) + ")");
		uint64_t stayed = 0;
		for(uint64_t count : pacer.GetFigures().stayed)
			stayed += count;
		Check(stayed > 900 && pacer.GetFigures().stayed[4] > stayed * 9 / 10, "display: the stays are no longer counted once the numbers wrapped round");
	}
	// ---- a picture that comes too late for the refresh the stream's rhythm gave it
	// goes to the next one, and says which one it was meant for; one whose time to be
	// handed over begins after the thread is needed elsewhere is not waited for
	{
		const Screen screen;
		DisplayPacer pacer;
		double ready = 700000.0;
		DisplayPacer::Plan plan;
		for(int i = 0; i < 100; i++, ready += 16683.0)
			plan = pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
		Check(plan.latchUs > 0.0 && !plan.late && !plan.cut, "display: a picture on time not given a refresh");
		// (a refresh and a bit later than its place: the refresh after the one meant)
		const double late = ready + screen.periodUs + 300.0;
		plan = pacer.Schedule(static_cast<int64_t>(late), 16683.0, screen.ClockAt(late), 6000.0);
		Check(plan.late && plan.latchUs > 0.0, "display: a picture a refresh late not said to be late");
		Check(plan.latchUs - static_cast<double>(late) < screen.periodUs + 700.0, "display: a late picture not given the first refresh it is in time for");
	}
	{
		const Screen screen;
		// (a picture ready just after a refresh's limit is kept until that refresh has gone by: a millisecond)
		double ready = screen.Refresh(std::ceil((700000.0 - screen.offsetUs) / screen.periodUs)) - 500.0;
		DisplayPacer pacer;
		DisplayPacer::Plan plan = pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
		Check(plan.latchUs > 0.0 && static_cast<double>(plan.presentAtUs) - ready > 400.0 && !plan.cut, "display: the test picture is not one that is kept back");
		// (the same with the thread needed 0.1 ms from now: handed over then, no refresh said)
		DisplayPacer other;
		plan = other.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0, static_cast<int64_t>(ready) + 100);
		Check(plan.cut && plan.latchUs == 0.0 && plan.presentAtUs == static_cast<int64_t>(ready) + 100 && other.GetFigures().cut == 1, "display: a picture waited for beyond the time the thread is needed");
		// (needed earlier than the picture is ready: at once)
		DisplayPacer third;
		plan = third.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0, static_cast<int64_t>(ready) - 5000);
		Check(plan.cut && plan.presentAtUs == static_cast<int64_t>(ready), "display: a picture handed over before it is ready because the thread was needed");
	}
	// ---- the pictures shown another way from now on (frame generation switched on,
	// a new try): the stream's rhythm starts from nothing, what was learnt of the
	// display is kept. A stream that begins: nothing is.
	{
		Screen screen;
		screen.cutoffUs = 1500.0;
		Stream stream;
		stream.count = 3000;
		DisplayPacer pacer;
		Play(screen, stream, true, 2000.0, &pacer);
		const double learnt = pacer.GetFigures().guardUs;
		const uint64_t pictures = pacer.GetFigures().pictures;
		Check(learnt >= 1300.0, "display: the test limit was not learnt (" + Limits(pacer) + ")");
		pacer.Restart();
		Check(pacer.GetFigures().guardUs == learnt && pacer.GetFigures().pictures == pictures && !pacer.Off(), "display: what was learnt of the display forgotten at a new start of the rhythm");
		// (the rhythm is: the next picture is given a refresh like the first of a stream, however far from the old line)
		const double ready = 900000000.0 + 7777.0;
		const DisplayPacer::Plan plan = pacer.Schedule(static_cast<int64_t>(ready), 16683.0, screen.ClockAt(ready), 2000.0);
		Check(plan.latchUs > 0.0 && !plan.late && static_cast<double>(plan.presentAtUs) - ready < 50.0 + learnt + 500.0 + 150.0 + 2.0, "display: the old rhythm still in use after a new start");
		pacer.Reset();
		Check(pacer.GetFigures().guardUs == 600.0 && pacer.GetFigures().pictures == 0, "display: something kept when a stream begins");
	}
	// ---- how late a turn may end: nearly a refresh, 5 ms at most
	Check(DisplayPacer::Slack(1.0e6 / 240.0) == 1.0e6 / 240.0 - 500.0 && DisplayPacer::Slack(1.0e6 / 60.0) == 5000.0 && DisplayPacer::Slack(0.0) == 2000.0,
			"display: how late a turn may end is not what it should be");
}

// ------------------------------------------------- frame generation, refresh by refresh

/// A stream, a game, a graphics card and a display, played against MotionTimeline the way
/// the renderer does (see RendererRefreshes.cpp).
struct TimelineRun
{
	double hz = 240.0;
	double fps = 59.94;
	double workUs = 5500.0; // from a picture being taken to the pair it makes being ready
	std::function<double(int)> busy; // more work than that for picture n (none: never)
	bool bridge = true;     // the motion goes on over a late picture (see RenderConfig::frameGenBridge)
	double fromUs = 3.0e6;  // what is shown counts from then on
	double carry = 0.25;    // share of the time between two pictures of the game (see RenderConfig::frameGenCarry)
	int step = 1;
	int count = 2400;
	std::function<double(int)> late = [](int) { return 0.0; }; // after its time; below 0: it never comes
	std::function<bool(int)> fresh = [](int) { return true; }; // the stream's picture n shows something new
};
struct TimelineResult
{
	double unevenMs = 0;    // from one picture shown to the next: how far the motion made is from the time gone by (RMS)
	double delayMs = 0;     // from the stream's own time to the screen
	double shownPerSec = 0; // different pictures
	double frozen = 0;      // share of the refreshes
	int backwards = 0, jumps = 0, gap = 0;
	double back = 0;        // the furthest the motion went back, in pictures of the stream
};

TimelineResult PlayTimeline(const TimelineRun &run)
{
	using psr::MotionTimeline;
	const double interval = 1.0e6 / run.fps, period = 1.0e6 / run.hz, start = 50000.0;
	MotionTimeline line;
	line.Reset(1.0e6 / 60.0);
	TimelineResult out;
	double refresh = 0.0, busyUntil = 0.0, last = -1.0e9, steps = 0.0, lags = 0.0;
	std::vector<std::pair<double, double>> shown; // refresh, instant
	const auto serve = [&](double until, bool ahead) {
		for(int more = 0; more < 200; more++)
		{
			MotionTimeline::Rules rules;
			rules.periodUs = period;
			rules.step = run.step;
			rules.handOverUs = 1900.0;
			rules.carryUs = std::min(run.carry * line.GapInUse() * line.Line().IntervalUs(), 16700.0);
			rules.reach = run.bridge ? 0.6 : 0.95;
			rules.carryMostUs = MotionTimeline::CarryMostUs(run.bridge, rules.carryUs, 25000.0, run.step * period);
			line.SetRules(rules);
			if(refresh - rules.handOverUs >= until && !(ahead && refresh < until + 20000.0 && line.Settled(refresh)))
				return;
			const MotionTimeline::Show show = line.At(refresh);
			if(show.kind != MotionTimeline::Kind::Nothing)
			{
				if(show.index < last - 1.0e-6)
				{
					out.backwards++;
					out.back = std::max(out.back, last - show.index);
				}
				last = show.index;
				// (once the stream's rhythm is known)
				if(show.kind != MotionTimeline::Kind::Repeat && refresh > start + run.fromUs)
					shown.emplace_back(refresh, show.index * interval);
			}
			refresh += period;
		}
	};
	bool any = false;
	for(int n = 0; n < run.count; n++)
	{
		const double off = run.late(n);
		if(off < 0.0)
			continue;
		const double arrival = start + n * interval + off, begin = std::max(arrival, busyUntil);
		serve(begin, false);
		line.Arrived(n, arrival);
		if(!run.fresh(n))
			continue;
		const double workUs = run.workUs + (run.busy ? run.busy(n) : 0.0);
		serve(begin + workUs, true);
		busyUntil = begin + workUs;
		line.Newest(n, any);
		any = true;
		line.Ready(n, busyUntil);
	}
	for(size_t i = 1; i < shown.size(); i++)
	{
		const double error = (shown[i].second - shown[i - 1].second) - (shown[i].first - shown[i - 1].first);
		steps += error * error;
	}
	for(const auto &[at, instant] : shown)
		lags += at - (start + instant);
	const double count = std::max<double>(1.0, static_cast<double>(shown.size()));
	out.unevenMs = std::sqrt(steps / count) / 1000.0;
	out.delayMs = lags / count / 1000.0;
	out.shownPerSec = shown.size() < 2 ? 0.0 : (count - 1.0) / ((shown.back().first - shown.front().first) / 1.0e6);
	out.frozen = static_cast<double>(line.GetFigures().frozen) / std::max<double>(1.0, static_cast<double>(line.GetFigures().refreshes));
	out.jumps = static_cast<int>(line.GetFigures().jumps);
	out.gap = line.GapInUse();
	return out;
}

// ------------------------------------------------------------------ what the graphics card is given to do

void CheckNetworkPlan()
{
	using psr::NetworkPlan;
	constexpr double kSixty = 1000.0 / 59.94, kThirty = 2.0 * kSixty;
	NetworkPlan::Costs fast; // a card that has time for a good deal
	fast.enlarging = 0.1;
	fast.motion = 2.2;
	fast.detail = 0.4;
	fast.network = 2.5;
	fast.finest = 13.5;
	const auto after = [](const NetworkPlan::Costs &costs, double gapMs, double pictures, bool wanted) {
		NetworkPlan plan;
		int64_t us = 1;
		for(int i = 0; i < 50; i++, us += static_cast<int64_t>(gapMs * 1000.0))
			plan.Decide(costs, gapMs, pictures, wanted, false, us);
		return plan;
	};
	Check(after(fast, kThirty, 3.0, true).Detail() && after(fast, kThirty, 3.0, true).HalfWay(), "network: a game at 30 has time for the picture half-way");
	Check(!after(fast, kThirty, 3.0, false).HalfWay(), "network: a picture half-way nobody asked for");
	Check(after(fast, kSixty, 1.0, true).Detail() && !after(fast, kSixty, 1.0, true).HalfWay(), "network: a game at 60 has no time for the picture half-way");
	Check(after(fast, kThirty, 7.0, true).Detail() && !after(fast, kThirty, 7.0, true).HalfWay(), "network: x4 on a game at 30: the detail, not the picture half-way");
	NetworkPlan::Costs faster = fast;
	faster.finest = 7.0;
	faster.network = 1.8;
	Check(after(faster, kSixty, 1.0, true).HalfWay(), "network: a faster card has the picture half-way at 60 too");
	NetworkPlan::Costs slow = fast;
	slow.motion = 10.5;
	slow.detail = 1.6;
	slow.network = 4.0;
	slow.finest = 25.0;
	Check(!after(slow, kSixty, 1.0, true).Detail() && !after(slow, kSixty, 1.0, true).HalfWay(), "network: a slow card is spared");
	Check(after(slow, kThirty, 3.0, true).Detail(), "network: that card has time for the detail of a game at 30");
	// ---- never measured: tried, then left out when it turns out too long, and not all the time
	{
		NetworkPlan plan;
		NetworkPlan::Costs learned;
		int64_t us = 1;
		plan.Decide(learned, kThirty, 3.0, true, false, us);
		Check(plan.Detail() && plan.DetailBegun() && !plan.HalfWay(), "network: the finest one is not tried before the other has shown how fast the card is");
		learned.network = 2.5;
		plan.Decide(learned, kThirty, 3.0, true, false, us += 33367);
		Check(plan.HalfWay() && plan.HalfWayBegun() && !plan.DetailBegun(), "network: what was never measured is tried");
		int used = 0, turns = 0;
		for(const int64_t until = us + int64_t{ 600 } * 1000000; us < until; us += 33367)
		{
			learned.finest = plan.HalfWayBegun() ? 0.0 : 28.0; // (measured from the next one on)
			plan.Decide(learned, kThirty, 3.0, true, false, us);
			used += plan.HalfWay() ? 1 : 0;
			turns++;
		}
		Check(used >= 6 && used < turns / 200, "network: what takes too long goes on: " + std::to_string(used) + " pictures of " + std::to_string(turns));
		learned = {};
		learned.network = 9.0; // (three times that has no chance)
		Check(!after(learned, kThirty, 1.0, true).HalfWay(), "network: the finest one is tried on a card that cannot have the time");
	}
	// ---- the card is busy with something else for a moment, once or every minute: what was left out
	// comes back, and as soon the twentieth time as the first
	const auto busy = [](const NetworkPlan::Costs &usual, double gapMs, double between, bool halfWay, int pictures, int every) {
		NetworkPlan plan;
		int64_t us = 1;
		int away = 0, awayDetail = 0;
		double finest = 0.0, detail = 0.0, motion = 0.0; // (what is not done is not measured: the last figure stays)
		for(int i = 0; i < pictures; i++, us += static_cast<int64_t>(gapMs * 1000.0))
		{
			const int at = i % every;
			const double slower = at >= 300 && at < 330 ? 3.0 : 1.0; // (a second of it)
			if(plan.HalfWay())
				finest = plan.HalfWayBegun() ? 0.0 : usual.finest * slower;
			// (the motion is only estimated for the detail)
			if(plan.Detail())
			{
				detail = plan.DetailBegun() ? 0.0 : usual.detail * slower;
				motion = plan.DetailBegun() ? 0.0 : usual.motion * slower;
			}
			NetworkPlan::Costs now = usual;
			if(i < 240)
				now.enlarging *= 0.4; // (some time to spare at first: a smaller window)
			now.motion = motion;
			now.network *= slower;
			now.finest = finest;
			now.detail = detail;
			plan.Decide(now, gapMs, between, halfWay, false, us);
			away += plan.HalfWay() ? 0 : 1;
			awayDetail += plan.Detail() ? 0 : 1;
		}
		return std::pair(static_cast<double>(away) / pictures, static_cast<double>(awayDetail) / pictures);
	};
	const auto [once, onceDetail] = busy(fast, kThirty, 3.0, true, 1800, 1800);
	Check(once > 0.003 && once < 0.14 && onceDetail < 0.14, "network: a second of a busy card costs the finest network " + std::to_string(100.0 * once) + " % of a minute");
	const auto [often, oftenDetail] = busy(fast, kThirty, 3.0, true, 36000, 1800);
	Check(often < 0.16 && oftenDetail < 0.16, "network: a second of a busy card every minute costs it " + std::to_string(100.0 * often) + " % of the time, the detail " + std::to_string(100.0 * oftenDetail));
	// (a game at 60, three pictures between two: from some time to spare to hardly any; what went well
	// comes back even where it would not have been begun)
	for(const auto &[enlarging, detailMs] : { std::pair(2.0, 0.6), std::pair(2.8, 0.6), std::pair(3.6, 0.6), std::pair(4.2, 0.6), std::pair(4.9, 0.4) })
	{
		NetworkPlan::Costs full;
		full.enlarging = enlarging;
		full.motion = 2.4;
		full.detail = detailMs;
		full.network = 2.0;
		const double load = NetworkPlan::CostMs(full, 3.0, true, false, false) / kSixty;
		const auto [none, detail] = busy(full, kSixty, 3.0, false, 36000, 3600);
		Check(none == 1.0 && detail > 0.01 && detail < 0.16, "network: on a card " + std::to_string(100.0 * load) + " % busy, a second of something else every minute costs the detail " + std::to_string(100.0 * detail) + " % of the time");
	}
	// ---- a window moved, a stream that stalls: what things take is forgotten for a moment, not what
	// there is time for
	{
		NetworkPlan plan;
		NetworkPlan::Costs full;
		full.enlarging = 4.5;
		full.motion = 2.4;
		full.detail = 0.6;
		full.network = 2.0;
		int64_t us = 1;
		int away = 0;
		for(int i = 0; i < 6000; i++, us += 16683)
		{
			NetworkPlan::Costs now = full;
			if(i < 240)
				now.enlarging *= 0.4;
			if(i % 1000 >= 900 && i % 1000 < 912)
				now.detail = 0.0;
			plan.Decide(now, kSixty, 3.0, false, false, us);
			away += plan.Detail() ? 0 : 1;
		}
		Check(away == 0, "network: a figure forgotten for a moment costs the detail " + std::to_string(away) + " pictures");
	}
	// ---- the finest one takes a second to load, and the other one gets a little slower meanwhile: it
	// is not given up before it has shown what it takes; nor waited for for ever
	{
		NetworkPlan plan;
		NetworkPlan::Costs now = fast;
		now.finest = 0.0;
		now.network = 3.4;
		int64_t us = 1;
		plan.Decide(now, kThirty, 3.0, true, false, us);
		Check(plan.HalfWay(), "network: the finest one begun on a guess");
		now.network = 5.4;
		int kept = 0;
		for(int i = 0; i < 150; i++)
		{
			plan.Decide(now, kThirty, 3.0, true, false, us += 33367);
			kept += plan.HalfWay() ? 1 : 0;
		}
		Check(kept >= 60 && kept < 100, "network: the finest one is left " + std::to_string(kept) + " pictures to show what it takes");
		plan.Reset();
		now.network = 4.2;
		plan.Decide(now, kThirty, 3.0, true, false, us += 33367);
		Check(plan.HalfWay(), "network: the finest one begun with little to spare");
		plan.Decide(now, kSixty, 1.0, true, false, us += 16683);
		Check(!plan.HalfWay(), "network: begun in a game at 30, it goes on in its menus at 60");
	}
	// ---- the detail first: no finest network in the place of what was given up for want of time
	{
		NetworkPlan plan;
		NetworkPlan::Costs now = fast;
		int64_t us = 1;
		plan.Decide(now, kThirty, 3.0, true, false, us);
		now.detail = 8.0;
		plan.Decide(now, kThirty, 3.0, true, false, us += 33367);
		Check(!plan.Detail() && !plan.HalfWay(), "network: the finest one takes the place of the detail");
		// (the same, the finest one being chosen only then)
		plan.Reset();
		plan.Decide(now, kThirty, 3.0, false, false, us += 33367);
		plan.Decide(now, kThirty, 3.0, false, false, us += 33367);
		Check(!plan.Detail(), "network: a detail there is no time for");
		now.detail = fast.detail;
		plan.Decide(now, kThirty, 3.0, true, false, us += 1000000);
		Check(!plan.Detail() && !plan.HalfWay(), "network: the finest one begun while the detail rests");
	}
	// ---- what went well in a game at 30 says nothing of one at 60; and what comes to take more than
	// there is time for is not tried for ever for having gone well once
	{
		NetworkPlan plan;
		NetworkPlan::Costs now = fast;
		int64_t us = 1;
		for(int i = 0; i < 300; i++)
			plan.Decide(now, kThirty, 3.0, false, false, us += 33367);
		Check(plan.Detail(), "network: the detail in a game at 30");
		now.enlarging = 6.5; // (95 % of the time there is at 60)
		now.network = 2.0;
		for(int i = 0; i < 60; i++)
			plan.Decide(now, kSixty, 3.0, false, false, us += 16683);
		Check(!plan.Detail(), "network: no time for the detail in its menus at 60");
		now.enlarging = 4.8; // (85 %)
		int on = 0;
		for(int i = 0; i < 3600; i++)
		{
			plan.Decide(now, kSixty, 3.0, false, false, us += 16683);
			on += plan.Detail() ? 1 : 0;
		}
		Check(on == 0, "network: begun at 60 without any time to spare, for having gone well at 30");
	}
	{
		NetworkPlan plan;
		NetworkPlan::Costs now;
		now.enlarging = 3.0;
		now.motion = 2.4;
		now.network = 2.0;
		int64_t us = 1;
		int begun = 0;
		for(int i = 0; i < 36000; i++, us += 16683)
		{
			// (after ten seconds, it takes nearly three times as long, for good)
			now.detail = plan.DetailBegun() ? 0.0 : i < 600 ? 0.6 : 1.6;
			plan.Decide(now, kSixty, 3.0, false, false, us);
			begun += i > 600 && plan.DetailBegun() ? 1 : 0;
		}
		Check(begun <= 2 && !plan.Detail(), "network: what takes too long now is tried " + std::to_string(begun) + " times for having gone well once");
	}
	// ---- nothing is begun without some time to spare
	{
		NetworkPlan::Costs now = fast;
		now.finest = 0.0;
		now.network = 4.8; // (85 % of the time there is, by the guess)
		Check(after(now, kThirty, 3.0, true).Detail() && !after(now, kThirty, 3.0, true).HalfWay(), "network: begun without any time to spare");
	}
	// ---- one pair of pictures nearer to each other than the others: is there time for it all?
	Check(NetworkPlan::Fits(fast, kThirty, 3.0, true, true, false) && !NetworkPlan::Fits(fast, kSixty, 1.0, true, true, false) && NetworkPlan::Fits(fast, kSixty, 1.0, true, false, false),
			"network: a pair nearer than the others is given what there is time for");
	// ---- what things take varies: the choice does not change its mind all the time
	{
		Random random;
		NetworkPlan plan;
		int changes = 0;
		bool before = false;
		for(int i = 0; i < 3000; i++)
		{
			NetworkPlan::Costs now = fast;
			now.finest = random.Around(19.9, 0.04); // too much to begin with, not to go on with, for a game at 30
			plan.Decide(now, kThirty, 3.0, true, false, 1 + i * int64_t{ 33367 });
			changes += plan.HalfWay() != before ? 1 : 0;
			before = plan.HalfWay();
		}
		Check(changes == 1, "network: the picture half-way comes and goes: " + std::to_string(changes) + " times");
	}
	// ---- no time at all, no picture at all between the two: nothing goes wrong
	Check(!after(fast, 4.0, 0.0, true).HalfWay(), "network: no picture half-way when none goes between");
	// ---- not wanted for a while says nothing of the time there is: back at once
	{
		NetworkPlan plan;
		plan.Decide(fast, kThirty, 3.0, true, false, 1);
		plan.Decide(fast, kThirty, 3.0, false, false, 33368);
		Check(!plan.HalfWay(), "network: a picture half-way that is not wanted any more");
		plan.Decide(fast, kThirty, 3.0, true, false, 66735);
		Check(plan.HalfWay(), "network: wanted again, it is there at once");
	}
	std::printf("  what the card is given to do: a game at 30 %.0f %% busy, at 60 %.0f %%\n", 100.0 * NetworkPlan::CostMs(fast, 3.0, true, true, false) / kThirty,
			100.0 * NetworkPlan::CostMs(fast, 1.0, true, false, false) / kSixty);
}

/// How near the pictures of a game come.
void CheckPairPace()
{
	using psr::PairPace;
	Random random;
	struct Run
	{
		int changes = 0;
		double uneven = 0; // the share of the time
		int near = 1;      // at the end
	};
	// gaps(n): how far the nth picture is from the one before; usual: what the delay is made for
	const auto play = [](PairPace &pace, int pictures, int64_t &us, const std::function<int(int)> &gaps, const std::function<int(int)> &usual) {
		Run run;
		for(int n = 0; n < pictures; n++)
		{
			const int gap = gaps(n);
			us += gap * int64_t{ 16683 };
			const int was = pace.Near();
			pace.Add(gap, usual(n), us);
			run.changes += pace.Near() != was ? 1 : 0;
			run.uneven += pace.Even() ? 0.0 : 1.0 / pictures;
		}
		run.near = pace.Near();
		return run;
	};
	const auto always = [](int g) { return [g](int) { return g; }; };
	{
		PairPace pace;
		int64_t us = 0;
		Run run = play(pace, 600, us, always(1), always(1));
		Check(run.near == 1 && run.uneven == 0.0, "pace: a game at 60");
		run = play(pace, 600, us, always(2), always(2));
		Check(run.near == 2 && run.uneven == 0.0, "pace: a game at 30 after its menus at 60 is even at once");
		run = play(pace, 1200, us, [](int n) { return n % 3 == 2 ? 2 : 1; }, always(2));
		Check(run.near == 1 && run.uneven > 0.97, "pace: a game at 45 is uneven");
		run = play(pace, 1200, us, always(2), always(2));
		Check(run.near == 2 && run.uneven < 0.3, "pace: back to an even 30");
	}
	// ---- a game at 30 that misses beats: one late, the next sooner
	for(const double late : { 0.01, 0.03, 0.05, 0.07 })
	{
		PairPace pace;
		int64_t us = 0;
		bool sooner = false;
		const Run run = play(pace, 18000, us, [&](int) {
			if(sooner)
			{
				sooner = false;
				return 1;
			}
			sooner = random.Next() < late;
			return sooner ? 3 : 2;
		}, always(2));
		// (ten minutes)
		Check(run.changes <= (late < 0.02 ? 6 : 80), "pace: a game at 30 with " + std::to_string(100.0 * late) + " % of its pictures late changes " + std::to_string(run.changes) + " times in ten minutes");
	}
	// ---- one that comes two or three apart, and now and then one: no going from the one to the other
	{
		PairPace pace;
		int64_t us = 0;
		const Run run = play(pace, 6000, us, [&](int) { const double x = random.Next(); return x < 0.03 ? 1 : x < 0.55 ? 2 : 3; }, always(3));
		Check(run.near == 2 && run.changes <= 12, "pace: a game at 25 is decided on its pictures two apart, for good (" + std::to_string(run.changes) + " changes)");
	}
}

/// Distalink's own pictures, made small and finished, or made at once.
void CheckOwnPlan()
{
	using psr::OwnPlan;
	constexpr double kSixty = 1000.0 / 59.94, kThirty = 2.0 * kSixty;
	// A card whose pictures take atOnce / finished, played for so many seconds: how often they were
	// finished, how many times that changed.
	struct Run
	{
		double share = 0;
		int changes = 0;
	};
	const auto play = [&](double gapMs, double pictures, double enlarging, double motion, double atOnce, double finished, double seconds, double slowStartS, bool allSlow = true) {
		OwnPlan plan;
		OwnPlan::Costs costs;
		Run run;
		int64_t turns = 0, kept = 0, sameWay = 0;
		for(int64_t us = 1; us < static_cast<int64_t>(seconds * 1.0e6); us += static_cast<int64_t>(gapMs * 1000.0))
		{
			const double slow = static_cast<double>(us) < slowStartS * 1.0e6 ? 6.0 : 1.0; // (the card wakes up, or is busy with something else)
			costs.enlarging = enlarging * (allSlow ? slow : 1.0);
			costs.motion = motion * (allSlow ? slow : 1.0);
			const bool was = plan.Finished();
			plan.Decide(costs, gapMs, pictures, us);
			if(plan.FinishedBegun())
				costs.finished = 0.0; // (forgotten: measured anew)
			run.changes += plan.Finished() != was ? 1 : 0;
			sameWay = plan.Finished() != was ? 0 : sameWay + 1;
			// (each way has its timer, which is read a few pictures later)
			double &measured = plan.Finished() ? costs.finished : costs.atOnce;
			const double takes = (plan.Finished() ? finished : atOnce) * slow;
			if(sameWay > 3 || turns < 1)
				measured = measured > 0.0 ? measured + (takes - measured) * 0.1 : takes;
			turns++;
			kept += plan.Finished() ? 1 : 0;
		}
		run.share = static_cast<double>(kept) / static_cast<double>(turns);
		return run;
	};
	const Run fast = play(kThirty, 3.0, 3.6, 2.6, 0.45, 0.95, 60.0, 0.0);
	Check(fast.share > 0.999 && fast.changes == 1, "own pictures: a fast card finishes them all, from the first");
	const Run woken = play(kThirty, 3.0, 3.6, 2.6, 0.45, 0.95, 60.0, 1.0);
	Check(woken.share > 0.85, "own pictures: a card that was half asleep at the start does not give them up for good");
	// (given up on what they took at a bad moment: tried again, and judged on what they take then)
	const Run held = play(kSixty, 3.0, 2.0, 2.6, 0.45, 0.95, 60.0, 3.0, false);
	Check(held.changes >= 3 && held.share > 0.8, "own pictures: a bad moment has them given up for good");
	const Run enlarging = play(kSixty, 3.0, 9.0, 2.6, 0.5, 1.1, 60.0, 0.0);
	Check(enlarging.share < 0.1, "own pictures: what the enlarging takes does not count");
	const Run slow = play(kSixty, 3.0, 2.0, 7.0, 1.8, 4.0, 600.0, 0.0);
	Check(slow.share < 0.06 && slow.changes < 30, "own pictures: a slow card is spared, and not tried all the time");
	// (they take far longer than the other way lets one think: tried less and less, for a moment)
	const Run misled = play(kSixty, 3.0, 2.0, 4.0, 0.5, 3.5, 600.0, 0.0);
	Check(misled.share < 0.01 && misled.changes >= 6 && misled.changes < 20, "own pictures: what does not fit is tried " + std::to_string(misled.changes / 2) + " times in ten minutes, " + std::to_string(100.0 * misled.share) + " % of them");
	const Run middling = play(kSixty, 1.0, 2.0, 5.5, 1.6, 3.6, 120.0, 0.0);
	Check(middling.share > 0.95, "own pictures: a card that has the time takes it");
	// ---- right at the limit, what things take going up and down: no changing its mind all the time
	{
		Random random;
		OwnPlan plan;
		OwnPlan::Costs costs;
		int changes = 0;
		for(int64_t us = 1; us < 120000000; us += 16683)
		{
			costs.enlarging = 2.0;
			costs.motion = random.Around(6.0, 0.03);
			costs.atOnce = 1.7;
			costs.finished = random.Around(6.2, 0.03);
			const bool was = plan.Finished();
			plan.Decide(costs, kSixty, 1.0, us);
			changes += plan.Finished() != was ? 1 : 0;
		}
		Check(changes == 1, "own pictures: the choice comes and goes: " + std::to_string(changes) + " times");
	}
	// ---- a game at 30 whose menus are at 60, on a card that only has the time at 30: back at 30, they
	// are finished again at once, however often it was given up in the menus
	{
		OwnPlan plan;
		OwnPlan::Costs costs;
		costs.enlarging = 3.0;
		costs.motion = 5.0;
		costs.atOnce = 1.8;
		costs.finished = 4.0;
		int64_t us = 1, late = 0;
		for(int round = 0; round < 12; round++)
		{
			// (in the menus for a moment, or for longer)
			for(int64_t until = us + (round % 2 == 0 ? 1500000 : 20000000); us < until; us += 16683)
				plan.Decide(costs, kSixty, 3.0, us);
			Check(!plan.Finished(), "own pictures: no time for them in the menus");
			const int64_t back = us;
			for(int64_t until = us + 20000000; us < until; us += 33367)
			{
				plan.Decide(costs, kThirty, 3.0, us);
				if(!plan.Finished())
					late = std::max(late, us - back);
			}
		}
		Check(late < 100000, "own pictures: back at 30 pictures a second, they are finished again at once");
	}
	{
		OwnPlan::Costs costs;
		costs.enlarging = 3.0;
		costs.motion = 5.0;
		costs.atOnce = 1.8;
		costs.finished = 4.0;
		Check(OwnPlan::Fits(costs, kThirty, 3.0, true) && !OwnPlan::Fits(costs, kSixty, 3.0, true) && OwnPlan::Fits(costs, kSixty, 3.0, false), "own pictures: a pair nearer than the others is given what there is time for");
	}
}

/// When the finest network may be asked for again.
void CheckNetworkRest()
{
	using psr::NetworkRest;
	constexpr double kSixty = 1000.0 / 59.94, kThirty = 2.0 * kSixty;
	NetworkRest rest;
	Check(rest.Allowed(1, kThirty), "network rest: nothing was given back");
	// ---- never enough time at the same pace: asked for less and less
	int64_t us = 1000000;
	int asked = 0;
	for(; us < int64_t{ 7200 } * 1000000; us += 33367)
	{
		if(rest.Allowed(us, kThirty))
		{
			asked++;
			us += 20000000; // (loaded, measured, no time for it)
			rest.GivenBack(us, kThirty);
		}
	}
	Check(asked >= 5 && asked <= 14, "network rest: asked for " + std::to_string(asked) + " times in two hours");
	// ---- given back in a menu at 60: back at 30, at once
	rest.Reset();
	rest.GivenBack(1000000, kSixty);
	Check(!rest.Allowed(2000000, kSixty), "network rest: not in the menu");
	Check(rest.Allowed(2100000, kThirty), "network rest: back at 30, it may be asked for at once");
	Check(rest.Allowed(2200000, kSixty), "network rest: once allowed, it is");
	// ---- of use for long, then not: the first rest again
	rest.Reset();
	rest.GivenBack(1000000, kThirty);
	Check(rest.Allowed(70000000, kThirty), "network rest: after a minute");
	rest.GivenBack(int64_t{ 3600 } * 1000000, kThirty);
	Check(rest.RestUs() == 60000000, "network rest: what goes wrong after an hour is something new");
}

void CheckTimeline()
{
	Random random;
	std::vector<double> chance;
	for(int i = 0; i < 6000; i++)
		chance.push_back(random.Next());
	const auto play = [](const char *what, const TimelineRun &run, double unevenMost, double delayMost, double shownLeast) {
		const TimelineResult r = PlayTimeline(run);
		std::printf("  %-44s uneven by %.2f ms, %.1f ms behind, %.1f pictures per second\n", what, r.unevenMs, r.delayMs, r.shownPerSec);
		const std::string told = std::string(what) + " (uneven by " + std::to_string(r.unevenMs) + " ms, " + std::to_string(r.delayMs) + " ms behind, " + std::to_string(r.shownPerSec) + " per second)";
		Check(r.backwards == 0, "timeline: the motion goes backwards: " + told);
		Check(r.jumps == 0, "timeline: the motion jumps: " + told);
		Check(r.unevenMs < unevenMost, "timeline: uneven: " + told);
		Check(r.delayMs < delayMost, "timeline: too late: " + told);
		Check(r.shownPerSec > shownLeast, "timeline: too few pictures: " + told);
		return r;
	};
	// ---- a game at the stream's rate, on a display that shows four refreshes for each picture
	TimelineRun run;
	const TimelineResult regular = play("a game at 60, 240 Hz", run, 0.25, 19.0, 239.0);
	Check(regular.gap == 1, "timeline: a game at 60 counted as slower");
	run.late = [&chance](int n) { return 6000.0 * chance[static_cast<size_t>(n)]; };
	const TimelineResult irregular = play("...arriving up to 6 ms late", run, 0.25, 23.5, 239.0);
	// (each priority costs what it says: a quarter, a half, a whole picture less to wait for)
	run.carry = 0.0;
	const TimelineResult quality = play("...nothing carried on", run, 0.25, 28.0, 239.0);
	run.carry = 0.5;
	const TimelineResult reactive = play("...half a picture carried on", run, 0.25, 19.5, 239.0);
	run.carry = 1.0;
	const TimelineResult fastest = play("...a whole one", run, 0.3, 15.5, 238.0);
	Check(quality.delayMs > irregular.delayMs + 3.0 && irregular.delayMs > reactive.delayMs + 3.0 && reactive.delayMs > fastest.delayMs + 3.0, "timeline: the priorities do not order the delay");
	// ---- half the refreshes
	run.carry = 0.25;
	run.step = 2;
	const TimelineResult half = play("...a new picture every other refresh", run, 0.4, 25.0, 119.0);
	Check(half.shownPerSec < 121.5, "timeline: more pictures than asked for");
	// ---- a game at half the stream's rate, one that misses a beat now and then, one at any pace
	run.step = 1;
	run.fresh = [](int n) { return n % 2 == 0; };
	const TimelineResult slow = play("a game at 30", run, 0.25, 42.0, 239.0);
	Check(slow.gap == 2, "timeline: a game at 30 not counted as such");
	std::vector<char> beat(6000, 0);
	for(int n = 0, k = 0; n < 6000; k++)
	{
		beat[static_cast<size_t>(n)] = 1;
		n += chance[static_cast<size_t>(k)] < 0.08 ? 3 : 2;
	}
	run.fresh = [&beat](int n) { return beat[static_cast<size_t>(n)] != 0; };
	play("a game at 30 that misses beats", run, 0.4, 42.0, 236.0);
	std::vector<char> loose(6000, 0);
	for(int n = 0, k = 0; n < 6000; k++)
	{
		loose[static_cast<size_t>(n)] = 1;
		n += chance[static_cast<size_t>(k)] < 0.5 ? 1 : 2;
	}
	run.fresh = [&loose](int n) { return loose[static_cast<size_t>(n)] != 0; };
	play("a game anywhere from 30 to 60", run, 0.4, 42.0, 238.0);
	// ---- a game at 30 and a card too busy for a few seconds: the motion falls behind, by no more
	// than there are pictures for, and is itself again right after. (It once stayed a picture too
	// far behind, with nothing but the console's own pictures to show.)
	{
		TimelineRun busy;
		busy.fresh = [](int n) { return n % 2 == 0; };
		busy.bridge = false;
		busy.step = 2;
		busy.count = 1200;
		busy.busy = [](int n) { return n > 300 && n < 480 ? 40000.0 : 0.0; };
		busy.fromUs = 11.0e6; // (the trouble is over at 8.0, what had piled up by then nearly two seconds later)
		play("a game at 30, the card busy until just now", busy, 0.6, 45.0, 117.0);
		busy.busy = {};
		const TimelineResult light = play("...never busy, late pictures not filled in", busy, 0.4, 40.0, 119.0);
		// (every picture of the game kept waiting for the one half-way: that much later, as even)
		busy.carry = 0.0;
		const TimelineResult plain = play("...nothing carried on", busy, 0.4, 48.0, 119.0);
		busy.workUs = 5500.0 + 11500.0;
		const TimelineResult halfWay = play("...and a picture half-way made first", busy, 0.4, 60.0, 119.0);
		Check(plain.delayMs > light.delayMs && halfWay.delayMs < plain.delayMs + 13.0, "timeline: the picture half-way costs more than what it takes");
	}
	// ---- pictures lost on the way: the motion goes on over them
	run.fresh = [](int) { return true; };
	run.late = [&chance](int n) { return chance[static_cast<size_t>(n) + 1] < 0.02 ? -1.0 : 3000.0 * chance[static_cast<size_t>(n)]; };
	const TimelineResult lossy = play("a picture in fifty lost", run, 0.5, 22.0, 238.0);
	Check(lossy.frozen < 0.005, "timeline: the motion freezes when a picture is lost");
	// ---- a stream that comes later from one moment on, for good: the motion waits, it does not go back
	for(const double hz : { 240.0, 144.0, 120.0, 60.0 })
	{
		for(const double later : { 25.0, 40.0, 60.0, 100.0, 180.0 })
		{
			TimelineRun held;
			held.hz = hz;
			held.late = [later](int n) { return n < 400 ? 0.0 : later * 1000.0; };
			const TimelineResult r = PlayTimeline(held);
			const std::string told = " (" + std::to_string(later) + " ms later from then on, at " + std::to_string(hz) + " Hz)";
			Check(r.back <= 0.1 + 1.0e-6, "timeline: the motion goes back by " + std::to_string(r.back) + " pictures" + told);
			Check(r.shownPerSec > hz * 0.98, "timeline: too few pictures" + told);
		}
	}
	// ---- a stream that does not have the rate it was asked for
	for(const double fps : { 30.0, 50.0, 119.88 })
	{
		TimelineRun other;
		other.fps = fps;
		other.count = static_cast<int>(fps * 20.0);
		other.workUs = 3000.0;
		other.late = [&chance](int n) { return 2000.0 * chance[static_cast<size_t>(n)]; };
		const TimelineResult r = PlayTimeline(other);
		std::printf("  %-44s uneven by %.2f ms, %.1f ms behind, %.1f pictures per second\n", ("60 asked for, " + std::to_string(static_cast<int>(fps)) + " sent").c_str(), r.unevenMs, r.delayMs, r.shownPerSec);
		Check(r.shownPerSec > 236.0 && r.delayMs < 1100.0 / fps + 8.0 && r.unevenMs < 0.5, "timeline: a stream at " + std::to_string(fps) + " when 60 was asked for: " + std::to_string(r.shownPerSec) + " pictures per second, "
				+ std::to_string(r.delayMs) + " ms behind, uneven by " + std::to_string(r.unevenMs) + " ms");
	}
	// ---- the stream's rate, told from its arrivals alone: never by mistake when the link is poor
	// (pictures milliseconds off, a hold-up now and then), and always when it is another one
	{
		const auto arrivals = [](double fps, double spreadUs, double holdUpUs, double everyUs, double seconds, uint32_t seed) {
			Random random;
			random.state = seed;
			std::vector<double> at;
			double last = 0.0, held = everyUs;
			for(int n = 0; n < static_cast<int>(fps * seconds); n++)
			{
				const double sent = 50000.0 + n * 1.0e6 / fps;
				// (about a bell: the sum of a few)
				double off = 0.0;
				for(int i = 0; i < 6; i++)
					off += random.Next() - 0.5;
				double came = sent + 3.0 * spreadUs + off * 1.41 * spreadUs;
				if(everyUs > 0.0 && sent > held)
				{
					if(sent < held + holdUpUs)
						came = std::max(came, held + holdUpUs);
					else
						held += everyUs;
				}
				last = std::max(last + 30.0, came);
				at.push_back(last);
			}
			return at;
		};
		int mistakes = 0;
		for(const double spreadUs : { 2000.0, 3000.0, 4000.0 })
		{
			for(const double everyUs : { 4.0e6, 10.0e6 })
			{
				for(uint32_t seed = 1; seed <= 6; seed++)
				{
					psr::StreamLine line;
					line.Reset(1.0e6 / 60.0);
					int64_t n = 0;
					for(const double at : arrivals(59.94, spreadUs, 60000.0, everyUs, 300.0, seed))
						mistakes += line.Add(n++, at) ? 1 : 0;
				}
			}
		}
		std::printf("  a poor link, three hours of it: the stream taken for another rate %d time(s)\n", mistakes);
		Check(mistakes == 0, "timeline: a poor link taken for a stream at another rate, " + std::to_string(mistakes) + " time(s)");
		for(const double fps : { 25.0, 30.0, 50.0, 55.0, 119.88 })
		{
			for(const double spreadUs : { 300.0, 2000.0, 4000.0 })
			{
				psr::StreamLine line;
				line.Reset(1.0e6 / 60.0);
				int64_t n = 0;
				for(const double at : arrivals(fps, std::min(spreadUs, 0.2e6 / fps), 0.0, 0.0, 20.0, 3))
					line.Add(n++, at);
				Check(std::fabs(line.IntervalUs() * fps / 1.0e6 - 1.0) < 0.01,
						"timeline: a stream at " + std::to_string(fps) + " (" + std::to_string(spreadUs / 1000.0) + " ms off) taken for one every " + std::to_string(line.IntervalUs() / 1000.0) + " ms");
			}
		}
	}
	// ---- a display that is not a multiple of the stream
	run.late = [&chance](int n) { return 3000.0 * chance[static_cast<size_t>(n)]; };
	run.hz = 144.0;
	play("a game at 60, 144 Hz", run, 0.9, 22.0, 143.0);
	run.hz = 165.0;
	play("a game at 60, 165 Hz", run, 0.9, 22.0, 164.0);
	// ---- a screen where nothing moves: the picture stays, nothing is made, and what comes next goes from it
	{
		psr::MotionTimeline line;
		line.Reset(16683.0);
		psr::MotionTimeline::Rules rules;
		rules.periodUs = 1.0e6 / 240.0;
		line.SetRules(rules);
		double at = 0.0;
		int made = 0;
		for(int n = 0; n < 400; n++)
		{
			line.Arrived(n, n * 16683.0);
			if(n < 100)
			{
				line.Newest(n, n > 0);
				line.Ready(n, n * 16683.0 + 5000.0);
			}
			else
				line.Still(n);
			for(; at < n * 16683.0 + 9000.0; at += rules.periodUs)
			{
				const auto kind = line.At(at).kind;
				if(n > 110 && kind != psr::MotionTimeline::Kind::Repeat)
					made++;
			}
		}
		Check(made == 0, "timeline: " + std::to_string(made) + " pictures made on a screen where nothing moves");
		Check(line.GetFigures().frozen < 10, "timeline: a screen where nothing moves counted as frozen");
	}
}

// ------------------------------------------------------------------ colour tables

void CheckColorTables()
{
	std::string why;
	const auto swap = psr::ColorTable::Parse("TITLE \"red and blue\"\r\n# a comment\r\nLUT_3D_SIZE 2\r\n0 0 0\r\n0 0 1\r\n0 1 0\r\n0 1 1\r\n1 0 0\r\n1 0 1\r\n1 1 0\r\n1 1 1\r\n", why);
	Check(swap && swap->size == 2 && swap->values.size() == 32, "colour table: a good one refused (" + why + ")");
	// (red goes fastest: the second point is pure red, which this table turns into blue)
	Check(swap->values[4] == 0.0f && swap->values[6] == 1.0f && swap->values[7] == 1.0f, "colour table: its points are not where they should be");
	const auto curves = psr::ColorTable::Parse("LUT_1D_SIZE 3\n0 0 0\n0.25 0.5 0.75\n1 1 1\n", why);
	Check(curves && curves->size == 33, "colour table: three curves refused (" + why + ")");
	// (the middle of the grey axis: 16 of 32 in each direction)
	const size_t middle = (16u * 33u * 33u + 16u * 33u + 16u) * 4u;
	Check(std::fabs(curves->values[middle] - 0.25f) < 1.0e-4f && std::fabs(curves->values[middle + 1] - 0.5f) < 1.0e-4f && std::fabs(curves->values[middle + 2] - 0.75f) < 1.0e-4f, "colour table: the curves are not followed");
	for(const char *bad : { "", "hello", "LUT_3D_SIZE 2\n0 0 0\n", "LUT_3D_SIZE 2\n0 0 0\n0 0\n", "LUT_3D_SIZE 500\n0 0 0\n", "LUT_3D_SIZE nan\n", "LUT_3D_SIZE 2\nDOMAIN_MAX 0 0 0\n",
				 "LUT_3D_SIZE 2\nDOMAIN_MAX 100 100 100\n0 0 0\n0 0 1\n0 1 0\n0 1 1\n1 0 0\n1 0 1\n1 1 0\n1 1 1\n", "LUT_1D_SIZE 1\n0 0 0\n" })
	{
		why.clear();
		Check(!psr::ColorTable::Parse(bad, why) && !why.empty(), std::string("colour table: accepted, or refused without a word: ") + bad);
	}
}

// ------------------------------------------------------ the watch on NVIDIA Reflex

/// What a driver does with the wait it is given before each picture.
struct ReflexDriver
{
	/// It leaves at least this long between the ends of two waits: a limit of
	/// pictures per second (0: none).
	double limitUs = 0.0;
	/// The card's work on a picture. When `holdsForCard`, the wait lasts until the
	/// card has done with the picture just handed over: what the low latency mode
	/// is for, so that the next picture is not queued behind it.
	double cardUs = 1000.0;
	bool holdsForCard = false;
};

struct ReflexRun
{
	int saidAfter = 0;  // pictures shown when the watch said the stream was held back (0: never)
	int lost = 0;       // pictures of the stream never shown until then
	int64_t keptUs = 0; // what the driver kept pictures back until then, in all
};

/// A stream whose pictures come every `streamUs`, shown by a thread that takes
/// `workUs` on each and then gives the driver its wait, as the renderer does: what
/// the wait cost is worked out by the renderer's own arithmetic (ReflexWatch::KeptBack)
/// and the card is told busy by its own rule (ReflexWatch::CardBusy). Only the
/// latest picture that has come is kept, as with the pacing for the shortest delay.
ReflexRun RunReflex(double streamUs, double workUs, const ReflexDriver &driver, int pictures)
{
	psr::ReflexWatch watch;
	ReflexRun run;
	double now = 0.0, lastWaitEnd = -1.0e9, cardFree = 0.0;
	double nextArrival = 0.0; // when the next picture not yet taken comes
	for(int shown = 1; shown <= pictures; shown++)
	{
		// The thread takes the latest picture that has come, or waits for the next.
		if(now >= nextArrival + streamUs)
		{
			const double behind = std::floor((now - nextArrival) / streamUs);
			run.lost += static_cast<int>(behind);
			nextArrival += behind * streamUs;
		}
		now = std::max(now, nextArrival);
		nextArrival += streamUs;
		now += workUs; // drawn, handed to the card and presented
		cardFree = std::max(cardFree, now) + driver.cardUs;
		// The driver's wait.
		const double before = now;
		double after = now + 2.0;
		if(driver.limitUs > 0.0)
			after = std::max(after, lastWaitEnd + driver.limitUs);
		if(driver.holdsForCard)
			after = std::max(after, cardFree);
		lastWaitEnd = after;
		now = after;
		// The picture that waits when it ends, if any: the latest of those that came
		// meanwhile, the others having been replaced by it.
		double due = 0.0;
		uint64_t replaced = 0;
		if(nextArrival < after)
		{
			replaced = static_cast<uint64_t>(std::floor((after - nextArrival) / streamUs));
			due = nextArrival + static_cast<double>(replaced) * streamUs;
		}
		const int64_t kept = psr::ReflexWatch::KeptBack(static_cast<int64_t>(before), static_cast<int64_t>(after), static_cast<int64_t>(due), replaced, streamUs);
		run.keptUs += kept;
		if(watch.Add(kept, psr::ReflexWatch::CardBusy(driver.cardUs, streamUs)))
		{
			run.saidAfter = shown;
			return run;
		}
	}
	return run;
}

void CheckReflexWatch()
{
	using psr::ReflexWatch;
	const double stream = 1.0e6 / 59.94;

	// ---- the arithmetic the renderer uses
	// A wait with no picture waiting, or that ends before the picture comes, costs nothing.
	Check(ReflexWatch::KeptBack(1000, 9000, 0, 0, stream) == 0, "reflex: a wait with no picture waiting costs something");
	Check(ReflexWatch::KeptBack(1000, 9000, 9000, 0, stream) == 0 && ReflexWatch::KeptBack(1000, 9000, 12000, 0, stream) == 0,
			"reflex: a wait that ends before the picture comes costs something");
	// A picture that came during the wait is kept from then on; one that was there
	// before it, for the whole wait.
	Check(ReflexWatch::KeptBack(1000, 9000, 6000, 0, stream) == 3000, "reflex: a picture that came during the wait is not kept back from its coming");
	Check(ReflexWatch::KeptBack(1000, 9000, 500, 0, stream) == 8000, "reflex: a picture that was there before the wait is not kept back for the whole wait");
	// Each picture replaced meanwhile counts for the time between two pictures.
	Check(ReflexWatch::KeptBack(1000, 9000, 6000, 2, 16683.0) == 3000 + 33366, "reflex: pictures replaced during the wait do not count for their interval");
	Check(ReflexWatch::KeptBack(1000, 9000, 0, 1, 16683.0) == 16683, "reflex: a picture replaced counts for nothing when none waits");
	// (a picture that waits for a later time of its own, with the smoother pacings, takes nothing off a lost one)
	Check(ReflexWatch::KeptBack(1000, 9000, 12000, 1, 16683.0) == 16683, "reflex: a picture that is not due yet hides one that was replaced");
	// (times that make no sense count for nothing)
	Check(ReflexWatch::KeptBack(9000, 1000, 500, 0, stream) == 0, "reflex: a wait that ends before it began costs something");
	// A presentation handed over as usual keeps nothing back; a long one, all of it past a millisecond.
	Check(ReflexWatch::PresentKept(40) == 0 && ReflexWatch::PresentKept(ReflexWatch::kPresentUs) == 0 && ReflexWatch::PresentKept(-5) == 0,
			"reflex: an ordinary presentation keeps the picture back");
	Check(ReflexWatch::PresentKept(4500) == 3500, "reflex: a long presentation does not count past its first millisecond");
	// The card is the limit when its work takes about all the time the stream gives it.
	Check(!ReflexWatch::CardBusy(3000.0, stream) && !ReflexWatch::CardBusy(stream * 0.89, stream), "reflex: a card with time to spare is called busy");
	Check(ReflexWatch::CardBusy(stream * 0.91, stream) && ReflexWatch::CardBusy(20000.0, stream), "reflex: a card whose work fills the stream's time is not called busy");
	Check(!ReflexWatch::CardBusy(20000.0, 0.0), "reflex: a card is called busy without knowing the stream's pace");

	// ---- a driver that holds nothing, or whose limit is above the stream's rate (its
	// waits end before the next picture comes): nothing to say, ever, and nothing kept.
	{
		ReflexDriver driver;
		const ReflexRun none = RunReflex(stream, 3000.0, driver, 200000);
		Check(none.saidAfter == 0 && none.keptUs == 0 && none.lost == 0, "reflex: a driver that holds nothing is said to hold the stream back");
		driver.limitUs = 1.0e6 / 62.0;
		const ReflexRun above = RunReflex(stream, 3000.0, driver, 200000);
		Check(above.saidAfter == 0 && above.keptUs == 0 && above.lost == 0, "reflex: a limit above the stream's rate is said to hold the stream back");
		// (what a driver keeps to on a 240 Hz display with a variable refresh rate and V-Sync)
		driver.limitUs = 1.0e6 / 224.0;
		Check(RunReflex(stream, 9000.0, driver, 200000).saidAfter == 0, "reflex: the limit of a 240 Hz display is said to hold a stream at 60 back");
	}
	// ---- a limit just under the stream's rate (59 pictures per second: a 60 Hz
	// display with a variable refresh rate and V-Sync). The waits end a quarter of a
	// millisecond later at each picture. For the first fifty that costs nothing (the
	// next picture has not come yet); then each picture waits a little longer than
	// the one before, until one would be lost. Found before that.
	{
		ReflexDriver driver;
		driver.limitUs = 1.0e6 / 59.0;
		const ReflexRun run = RunReflex(stream, 3000.0, driver, 2000);
		Check(run.saidAfter > 0 && run.saidAfter <= 90, "reflex: a limit just under the stream's rate was found after " + std::to_string(run.saidAfter) + " pictures");
		Check(run.lost == 0, "reflex: " + std::to_string(run.lost) + " pictures were lost before a limit under the stream's rate was found");
		// ...and whatever the card's own work, short of being the limit itself: a long
		// upscaling (12 ms of the 16.7) hides nothing.
		driver.cardUs = 12000.0;
		const ReflexRun loaded = RunReflex(stream, 3000.0, driver, 2000);
		Check(loaded.saidAfter > 0 && loaded.saidAfter <= 90 && loaded.lost == 0,
				"reflex: with a long upscaling, a limit under the stream's rate was found after " + std::to_string(loaded.saidAfter) + " pictures");
	}
	// ---- a limit well under it (50, 30 pictures per second): found at once. At 30,
	// one picture in two is lost whatever the wait of the one that is shown.
	{
		ReflexDriver driver;
		driver.limitUs = 20000.0;
		const ReflexRun at50 = RunReflex(stream, 3000.0, driver, 2000);
		Check(at50.saidAfter > 0 && at50.saidAfter <= 30, "reflex: a limit of 50 pictures per second was found after " + std::to_string(at50.saidAfter) + " pictures");
		driver.limitUs = 33333.0;
		const ReflexRun at30 = RunReflex(stream, 3000.0, driver, 2000);
		Check(at30.saidAfter > 0 && at30.saidAfter <= 6, "reflex: a limit of 30 pictures per second was found after " + std::to_string(at30.saidAfter) + " pictures");
	}
	// ---- a card that is the limit: 20 ms of work on each picture of a stream that
	// gives it 16.7. The driver holds each picture until the card is free, pictures
	// are lost (they would be anyway), and that is what Reflex is for: left alone.
	{
		ReflexDriver driver;
		driver.cardUs = 20000.0;
		driver.holdsForCard = true;
		const ReflexRun run = RunReflex(stream, 3000.0, driver, 20000);
		Check(run.saidAfter == 0, "reflex: the waits of a card that is the limit are held against the driver");
		Check(run.lost > 1000 && run.keptUs > 0, "reflex: a card slower than the stream loses no picture: the check checks nothing");
		// The same waits from a card that has the time (the driver holding the stream
		// for another reason) are not left alone.
		driver.cardUs = 5000.0;
		driver.holdsForCard = false;
		driver.limitUs = 20000.0;
		Check(RunReflex(stream, 3000.0, driver, 20000).saidAfter > 0, "reflex: the same waits with a card that has the time are left alone");
	}

	// ---- waits that are short stay unsaid however long they go on; a little longer
	// (over half a millisecond a picture), they are said, once.
	{
		ReflexWatch watch;
		for(int i = 0; i < 100000; i++)
			Check(!watch.Add(400, false), "reflex: waits of 0.4 ms were held against the driver");
		Check(watch.KeptUs() == 400 * ReflexWatch::kPictures && watch.Pictures() == ReflexWatch::kPictures, "reflex: the watch's sum is not that of the pictures it watches");
	}
	{
		ReflexWatch watch;
		int said = 0, at = 0;
		for(int i = 1; i <= 1000; i++)
		{
			if(watch.Add(600, false))
			{
				said++;
				at = i;
			}
		}
		Check(said == 1 && at == 101, "reflex: waits of 0.6 ms were said " + std::to_string(said) + " times, first at picture " + std::to_string(at));
		// (and anew after a reset)
		watch.Reset();
		Check(watch.KeptUs() == 0 && watch.Pictures() == 0, "reflex: a reset keeps what was kept back");
		said = 0;
		for(int i = 1; i <= 100; i++)
			said += watch.Add(600, false) ? 1 : 0;
		Check(said == 0 && watch.Pictures() == 100 && watch.Add(600, false), "reflex: a watch that was reset does not start anew");
	}
	// ---- a driver that keeps to its limit inside the presentations (4 ms each): the
	// same, by what the presentations took.
	{
		ReflexWatch watch;
		int at = 0;
		for(int i = 1; i <= 200 && at == 0; i++)
			at = watch.Add(ReflexWatch::PresentKept(4000), false) ? i : 0;
		Check(at == 21, "reflex: presentations of 4 ms were held against the driver at picture " + std::to_string(at));
	}
	// ---- pictures made while the card is the limit count for nothing, and still
	// take their place among the pictures watched.
	{
		// (a heavy stretch, then the card has the time again and the driver still holds)
		ReflexWatch watch;
		for(int i = 0; i < 500; i++)
			Check(!watch.Add(8000, true), "reflex: a wait while the card is the limit was held against the driver");
		Check(watch.KeptUs() == 0, "reflex: waits while the card is the limit add up");
		int at = 0;
		for(int i = 1; i <= 200 && at == 0; i++)
			at = watch.Add(1000, false) ? i : 0;
		Check(at == 61, "reflex: after a heavy stretch, waits of 1 ms were said at picture " + std::to_string(at));
	}
	{
		// (one picture in two: half the pictures watched count, 36 ms in all, under the limit)
		ReflexWatch watch;
		for(int i = 0; i < 10000; i++)
			Check(!watch.Add(600, i % 2 == 0), "reflex: waits of 0.6 ms one picture in two were held against the driver");
		Check(watch.KeptUs() == 600 * ReflexWatch::kPictures / 2, "reflex: pictures of a busy card do not take their place among those watched");
	}
	{
		// (one picture in three: 80 of the 120 count, and 1 ms each is over the limit at the 61st of them)
		ReflexWatch watch;
		int at = 0;
		for(int i = 1; i <= 400 && at == 0; i++)
			at = watch.Add(1000, i % 3 == 0) ? i : 0;
		Check(at == 91, "reflex: with one picture in three made by a busy card, waits of 1 ms were said at picture " + std::to_string(at));
	}
	// ---- one long halt is not a limit being kept to (the display changing mode, the
	// driver busy for a moment); nor are three in two seconds. Four are.
	{
		ReflexWatch watch;
		Check(!watch.Add(300000, false), "reflex: one long halt was held against the driver");
		for(int i = 0; i < 30; i++)
			Check(!watch.Add(0, false), "reflex: nothing kept back, and held against the driver");
		Check(!watch.Add(250000, false) && !watch.Add(40000, false), "reflex: three halts were held against the driver");
		Check(watch.Add(21000, false), "reflex: four halts in two seconds were not held against the driver");
	}
	// ...and halts as far apart as the pictures watched never add up: there is only
	// ever one of them among those.
	{
		ReflexWatch watch;
		for(int i = 0; i < 100; i++)
		{
			Check(!watch.Add(1000000, false), "reflex: halts far apart were held against the driver");
			Check(watch.KeptUs() == ReflexWatch::kMostEachUs, "reflex: a halt counts for more than a picture may");
			for(int j = 1; j < ReflexWatch::kPictures; j++)
				Check(!watch.Add(0, false), "reflex: nothing kept back, and held against the driver");
		}
	}
	// Times that make no sense (a clock read twice in the wrong order) count for nothing.
	{
		ReflexWatch watch;
		for(int i = 0; i < 1000; i++)
			Check(!watch.Add(-5000, false), "reflex: a negative wait was held against the driver");
		Check(watch.KeptUs() == 0, "reflex: negative waits add up");
	}
}

// ------------------------------------------------------------------ the picture behind the interface

using psr::LightOf;
using psr::LoadPicture;
using psr::MenuPresses;
using psr::LookAt;
using psr::PictureLight;
using psr::Reduced;
using psr::SavePicture;
using psr::Scenes;
using psr::ShadeFor;
using psr::StillPicture;

StillPicture Plain(int width, int height, int level)
{
	StillPicture picture;
	picture.width = width;
	picture.height = height;
	picture.pixels.assign(static_cast<size_t>(width) * height * 4, static_cast<uint8_t>(level));
	return picture;
}

/// A picture is worth keeping when it shows something; white words are readable on any.
void CheckBackdrop()
{
	Check(!LookAt(Plain(640, 360, 0)).Worth(), "a black picture kept");
	Check(!LookAt(Plain(640, 360, 200)).Worth(), "a plain grey picture kept");
	StillPicture half = Plain(640, 360, 0);
	std::fill(half.pixels.begin() + static_cast<std::ptrdiff_t>(half.pixels.size() / 2), half.pixels.end(), static_cast<uint8_t>(180));
	Check(LookAt(half).Worth(), "a picture that shows something refused");
	Check(!LookAt(StillPicture{}).Worth(), "a picture without pixels kept");

	// The button that calls the console's menu also leaves it: whichever a press was, the picture
	// a stream leaves is the game's.
	{
		constexpr int64_t s = 1000000;
		MenuPresses menu;
		Check(!menu.Shown(5 * s), "a menu nobody called");
		Check(menu.Pressed(10 * s), "the game not kept when its menu is called");
		Check(menu.Shown(20 * s) && !menu.Shown(75 * s), "the menu taken for gone too soon, or for good");
		Check(!menu.Pressed(40 * s), "the console's menu kept as the game, when it is left");
		Check(menu.Shown(95 * s) && !menu.Shown(105 * s), "a second press not counted from its own time");
		Check(!menu.Pressed(180 * s) && menu.Pressed(191 * s), "a picture of the game kept for ever, or not long enough");
		menu.Clear();
		Check(!menu.Shown(192 * s) && menu.Pressed(192 * s), "a stream that starts from the one before");
	}

	const PictureLight light = LightOf(half);
	Check(light.top < 2.0f && light.bottom > 178.0f, "the light of the top or of the bottom misread");
	Check(LightOf(Plain(640, 360, 255)).left > 254.0f, "white misread");
	Check(LightOf(StillPicture{}).left == 0.0f, "the light of nothing");
	Check(LightOf(Plain(3, 3, 90)).top >= 0.0f, "a tiny picture");

	// What is left of the picture's light under the shades, against white words: 4.5 to 1 at least.
	const auto linear = [](double level) { const double v = level / 255.0; return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
	for(int level = 0; level <= 255; level += 5)
	{
		for(const float veil : { 0.0f, 0.34f, 0.8f })
		{
			const float shade = ShadeFor(static_cast<float>(level), veil);
			Check(shade >= 0.0f && shade <= 0.85f, "a shade out of its limits");
			const double left = 20.0 + (level - 20.0) * (1.0 - veil) * (1.0 - shade);
			Check(level < 20 || 1.05 / (linear(left) + 0.05) >= 4.5, "white words on " + std::to_string(level) + " under a veil of " + std::to_string(veil) + " cannot be read");
		}
	}
	Check(ShadeFor(60.0f, 0.0f) == 0.0f, "a dark picture darkened for nothing");
}

/// The files of the pictures: a console's identifier never leads out of their folder.
void CheckSceneNames()
{
	std::vector<std::string> names;
	for(const char *id : { "aabbccddeeff", "manual-192.0.2.10", "manual-192.0.2.1", "..\\..\\settings", "../../x", "a/b", "a\\b", "C:evil", "", "xbox-F400", "nul", "a_b", "a.b" })
	{
		const std::string name = Scenes::Name(id, false);
		Check(name.find_first_of("/\\:*?\"<>|") == std::string::npos && name.find("..") == std::string::npos, "an unsafe name of file: " + name);
		Check(name.starts_with("console-") && name.ends_with(".jpg") && !name.ends_with("-small.jpg"), "an unexpected name of file: " + name);
		Check(Scenes::Name(id, true) != name, "the small picture has the name of the large one");
		Check(std::find(names.begin(), names.end(), name) == names.end(), "two consoles with one file: " + name);
		names.push_back(name);
	}
	Check(Scenes::Name(std::string(4000, 'x'), false).size() < 100, "a name of file without end");
	const std::string capture = Scenes::CaptureName("Distalink 1.png", 1000, 5);
	Check(capture == Scenes::CaptureName("Distalink 1.png", 1000, 5) && capture.size() == 20, "a capture without a steady name");
	Check(capture != Scenes::CaptureName("Distalink 1.png", 1001, 5) && capture != Scenes::CaptureName("Distalink 1.png", 1000, 6)
			&& capture != Scenes::CaptureName("Distalink 2.png", 1000, 5), "two captures with one small picture");
}

/// Written and read again; what is not a picture is refused, and leaves what was there.
void CheckPictureFiles()
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("distalink-check-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(folder);
	StillPicture picture = Plain(640, 360, 40);
	for(int y = 0; y < 360; y++)
		for(int x = 320; x < 640; x++)
			picture.pixels[(static_cast<size_t>(y) * 640 + x) * 4 + 2] = 220; // (the right half red)
	Check(SavePicture(folder / "a.jpg", picture, 90), "a picture could not be written");
	const auto read = LoadPicture(folder / "a.jpg", 4000, 4000);
	Check(read && read->width == 640 && read->height == 360 && read->Usable(), "a picture could not be read again");
	const size_t at = (static_cast<size_t>(180) * 640 + 500) * 4;
	Check(std::abs(read->pixels[at + 2] - 220) < 12 && std::abs(read->pixels[at] - 40) < 12, "its colours changed");
	const auto smaller = LoadPicture(folder / "a.jpg", 200, 200);
	Check(smaller && smaller->width <= 200 && smaller->height <= 200 && smaller->width > 190, "a picture was not brought down");
	const StillPicture reduced = Reduced(picture, 64, 36);
	Check(reduced.Usable() && reduced.width == 64 && std::abs(reduced.pixels[(18 * 64 + 10) * 4] - 40) < 3, "a reduced picture is another one");
	std::ofstream(folder / "b.jpg", std::ios::binary) << "not a picture at all";
	Check(!LoadPicture(folder / "b.jpg", 100, 100), "a text read as a picture");
	Check(!LoadPicture(folder / "none.jpg", 100, 100), "a file that does not exist read");
	Check(!LoadPicture(std::vector<uint8_t>{}, 100, 100) && !LoadPicture(std::vector<uint8_t>(5000, 7), 100, 100), "noise read as a picture");
	Check(!SavePicture(folder / "a.jpg", StillPicture{}, 90) && LoadPicture(folder / "a.jpg", 1000, 1000), "nothing written over a picture");
	Check(!SavePicture(folder / "b.jpg" / "c.jpg", picture, 90), "a picture written inside a file");
	Scenes::WriteCapture(folder / "a.jpg", folder / "captures" / "one.jpg");
	Scenes::WriteCapture(folder / "a.jpg", folder / "captures" / "two.jpg");
	Check(!Scenes::WriteCapture(folder / "b.jpg", folder / "captures" / "three.jpg"), "a small picture of nothing");
	Scenes::SweepCaptures(folder / "captures", { "two.jpg" });
	Check(!std::filesystem::exists(folder / "captures" / "one.jpg") && std::filesystem::exists(folder / "captures" / "two.jpg"), "the small pictures were not swept");
	std::filesystem::remove_all(folder);
}

// ------------------------------------------------------------------- capture cards

using namespace psr;

std::vector<CaptureFormat> CardFormats(std::initializer_list<const char *> ids)
{
	std::vector<CaptureFormat> formats;
	for(const char *id : ids)
	{
		const std::optional<CaptureFormat> format = ParseCaptureFormat(id);
		Check(format.has_value() && format->Id() == id, std::string("the format ") + id + " does not survive being written down");
		formats.push_back(*format);
	}
	return formats;
}

void CheckCaptureChoice()
{
	const auto best = [](std::initializer_list<const char *> ids) {
		const auto chosen = BestCaptureFormat(CardFormats(ids));
		return chosen ? chosen->Id() : std::string("none");
	};
	const auto is = [&](const std::string &seen, const char *wanted, const char *card) { Check(seen == wanted, std::string(card) + ": " + seen + " chosen instead of " + wanted); };
	is(best({ "1920x1080@30:YUY2", "1920x1080@60:MJPEG", "1280x720@60:MJPEG", "1280x720@30:YUY2", "720x480@60:YUY2" }), "1920x1080@60:MJPEG", "a small USB 2 adapter");
	is(best({ "3840x2160@30:NV12", "2560x1440@60:NV12", "1920x1080@120:NV12", "1920x1080@60:NV12", "1920x1080@60:YUY2", "1920x1080@60:P010" }), "2560x1440@60:NV12", "a USB 3 card with 1440p");
	is(best({ "3840x2160@60:NV12", "3840x2160@60:P010", "3840x2160@144:MJPEG", "2560x1440@144:NV12", "1920x1080@240:NV12" }), "3840x2160@60:NV12", "a card with 4K at 60");
	is(best({ "3840x2160@30:NV12", "3840x2160@60:MJPEG", "1920x1080@60:NV12" }), "1920x1080@60:NV12", "4K at 60 only when compressed");
	is(best({ "3840x2160@30:NV12", "1920x1080@30:NV12" }), "3840x2160@30:NV12", "a card without 60");
	is(best({ "1920x1200@60:YUY2", "1920x1080@60:YUY2", "2560x1080@60:YUY2" }), "1920x1080@60:YUY2", "other shapes than a television's");
	is(best({ "1920x1080@120:NV12", "1920x1080@60:NV12", "1920x1080@240:NV12" }), "1920x1080@60:NV12", "several rates");
	is(best({ "1920x1080@60:P010" }), "1920x1080@60:P010", "HDR only");
	is(best({ "3840x2160@15:MJPEG", "320x240@60:YUY2" }), "none", "nothing to play with");
	Check(!BestCaptureFormat({}), "something chosen among nothing");

	const auto formats = CardFormats({ "1920x1080@60:NV12", "1920x1080@60:P010", "3840x2160@60:NV12", "1280x720@60:YUY2" });
	const auto chosen = [&](const char *id) { return ChooseCaptureFormat(formats, id)->Id(); };
	Check(chosen("1920x1080@60:P010") == "1920x1080@60:P010" && chosen("") == "3840x2160@60:NV12", "the user's choice is not kept");
	Check(chosen("1280x720@60:MJPEG") == "1280x720@60:YUY2", "the same picture in other pixels");
	Check(chosen("3840x2160@60:P010") == "3840x2160@60:NV12" && chosen("1280x720@60:P010") == "3840x2160@60:NV12", "HDR taken for the same picture");
	Check(chosen("not a format") == "3840x2160@60:NV12" && !ParseCaptureFormat("1920x1080@60:H264") && !ParseCaptureFormat("0x1080@60:NV12")
					&& !ParseCaptureFormat("1920x1080@:NV12") && !ParseCaptureFormat("1920x1080:NV12@60") && !ParseCaptureFormat("-1920x1080@60:NV12"),
			"a text taken for a format");

	// 59.94 and 60 are one choice, the faster of the two.
	std::vector<CaptureFormat> twice = CardFormats({ "1920x1080@60:NV12", "1920x1080@60:NV12" });
	twice[0].rate = 60000;
	twice[0].per = 1001;
	const auto offered = OfferedCaptureFormats(twice);
	Check(offered.size() == 1 && offered[0].per == 1 && twice[0].Id() == "1920x1080@60:NV12", "59.94 offered beside 60");
	const auto listed = OfferedCaptureFormats(CardFormats({ "1920x1080@60:YUY2", "3840x2160@30:NV12", "1920x1080@120:YUY2", "1920x1080@60:NV12" }));
	Check(listed.size() == 4 && listed[0].width == 3840 && listed[1].rate == 120 && listed[2].pixels == CapturePixels::Nv12, "the formats are not in order");
}

void CheckCaptureNames()
{
	for(const char *name : { "Game Capture HD60 X", "Elgato 4K X", "Cam Link 4K", "Live Gamer Ultra 2.1", "USB Video", "AVerMedia HD Capture GC573 1", "Decklink Video Capture", "Razer Ripsaw HD HDMI", "ShadowCast 2" })
		Check(LooksLikeCaptureCard(name, ""), std::string(name) + " is not taken for a card");
	for(const char *name : { "Insta360 Link 2", "OBS Virtual Camera", "HD Pro Webcam C920", "Elgato Facecam", "Integrated Camera", "Live Streamer CAM 313", "Razer Kiyo Pro", "Logitech BRIO", "USB Video Device" })
		Check(!LooksLikeCaptureCard(name, "\\\\?\\usb#vid_2e1a&pid_4c04&mi_00#9&3a2f&0&0000#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\global"), std::string(name) + " is taken for a card");
	const char *plain = "\\\\?\\usb#vid_534d&pid_2109&mi_00#7&2d1ab2&0&0000#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\global";
	Check(LooksLikeCaptureCard("HD Video", plain) && CaptureModel(plain) == "vid_534d&pid_2109&mi_00", "a card is not known by its maker");
	Check(CaptureModel("usb#vid_534d&pid_2109&mi_00#7&2d1ab2&0&0000") == "vid_534d&pid_2109&mi_00" && CaptureModel("").empty() && CaptureModel("nothing").empty(), "the model of a card");
	Check(SameCaptureName("Game Capture 4K60 Pro MK.2", "Game Capture 4K60 Pro MK.2 Audio") && SameCaptureName("AVerMedia HD Capture GC573 1", "HDMI (Live Gamer 4K GC573)"),
			"the sound of a card is not known by its name");
	Check(!SameCaptureName("Game Capture HD60 Pro", "Microphone (Sound Blaster AE-7)") && !SameCaptureName("Game Capture HD60 Pro", "What U Hear (Sound Blaster AE-7)")
					&& !SameCaptureName("USB Video", "Microphone (USB Audio Device)") && !SameCaptureName("Elgato Video Capture", "Elgato Wave:3"),
			"any sound input is taken for a card's");
}

void CheckCapturePlaces()
{
	CapturePlaces places;
	places.Start(60.0);
	Random random;
	int64_t place = 0;
	// (ten minutes of a console at 59.94 through a card said to be at 60, its times off by up to 3 ms)
	for(int i = 0; i < 36000; i++)
		place = places.Next(static_cast<int64_t>(i * 1.0e6 / 59.94 + random.Next() * 3000.0));
	Check(place == 35999 && places.Missing() == 0, "pictures missing from a card that sends them all");
	places.Start(60.0);
	int64_t lost = 0;
	for(int i = 0; i < 6000; i++)
	{
		if(i % 100 == 50 || i % 100 == 51 || i % 100 == 80)
			lost++;
		else
			place = places.Next(static_cast<int64_t>(i * 1.0e6 / 60.0 + random.Next() * 3000.0));
	}
	Check(place == 5999 && static_cast<int64_t>(places.Missing()) == lost, "the missing pictures are not the ones that are missing");
	places.Start(60.0);
	Check(places.Next(-1) == 0 && places.Next(-1) == 1 && places.Next(5) == 2 && places.Next(4) == 3 && places.Next(0) == 4, "a card without times");
	const uint64_t before = places.Missing();
	Check(places.Next(3600ll * 1000000) <= 700 && places.Missing() == before, "an hour of silence is not an hour of lost pictures");
}

void CheckCapturePixels()
{
	Random random;
	const auto any = [&] { return static_cast<uint8_t>(random.Next() * 255.9); };
	for(const int width : { 2, 16, 34, 642, 1920 })
	{
		const int height = 6;
		const ptrdiff_t inStride = width * 2 + 6, lumaStride = width + 5, chromaStride = width + 9;
		std::vector<uint8_t> in(static_cast<size_t>(inStride * height)), luma(static_cast<size_t>(lumaStride * height), 7), chroma(static_cast<size_t>(chromaStride * height / 2), 7);
		for(uint8_t &value : in)
			value = any();
		for(const bool colourFirst : { false, true })
		{
			PackedToNv12(in.data(), inStride, luma.data(), lumaStride, chroma.data(), chromaStride, width, height, colourFirst);
			for(int y = 0; y < height; y++)
				for(int x = 0; x < width; x++)
				{
					Check(luma[static_cast<size_t>(y * lumaStride + x)] == in[static_cast<size_t>(y * inStride + x * 2 + (colourFirst ? 1 : 0))], "a point of a 4:2:2 picture is not its own");
					const auto colour = [&](int line) { return in[static_cast<size_t>(line * inStride + x * 2 + (colourFirst ? 0 : 1))]; };
					Check(chroma[static_cast<size_t>(y / 2 * chromaStride + x)] == (colour(y & ~1) + colour(y | 1) + 1) / 2, "a colour of a 4:2:2 picture is not its own");
				}
			for(int y = 0; y < height; y++)
				Check(luma[static_cast<size_t>(y * lumaStride + width)] == 7, "written past the end of a line");
		}
		const int half = width / 2;
		std::vector<uint8_t> u(static_cast<size_t>((half + 3) * height)), v(u.size());
		for(size_t i = 0; i < u.size(); i++)
		{
			u[i] = any();
			v[i] = any();
		}
		for(const int lines : { 1, 2 })
		{
			WeaveChroma(u.data(), v.data(), half + 3, chroma.data(), chromaStride, width, height, lines);
			for(int y = 0; y < height / 2; y++)
				for(int x = 0; x < half; x++)
				{
					const auto of = [&](const std::vector<uint8_t> &plane) {
						const size_t a = static_cast<size_t>(y * lines * (half + 3) + x), b = lines == 2 ? a + static_cast<size_t>(half + 3) : a;
						return (plane[a] + plane[b] + 1) / 2;
					};
					Check(chroma[static_cast<size_t>(y * chromaStride + x * 2)] == of(u) && chroma[static_cast<size_t>(y * chromaStride + x * 2 + 1)] == of(v), "two planes of colour are not woven as they should");
				}
		}
	}
}

// --------------------------------------------------------------- DLSS 5's file

void CheckDlss5()
{
	using namespace psr;
	Check(ParseDlss5Version("310.9.16.0") == Dlss5Version{ 310, 9, 16, 0 }, "a version is read");
	Check(Dlss5VersionText({ 310, 9, 16, 0 }) == "310.9.16.0", "and written the same");
	Check(ParseDlss5Version("310.10.0.0") > ParseDlss5Version("310.9.16.0"), "310.10 comes after 310.9.16");
	for(const char *text : { "", "310", "310.9.16", "310.9.16.0.1", "310.9.16.0 ", "310..16.0", "a.b.c.d", ".310.9.16", "-310.9.16.0", "310,9,16,0", "99999999.0.0.0" })
		Check(ParseDlss5Version(text) == Dlss5Version{}, std::string("not a version: ") + text);

	for(const char *card : { "NVIDIA GeForce RTX 5080", "NVIDIA GeForce RTX 5070 Ti", "NVIDIA GeForce RTX 5050 Laptop GPU", "NVIDIA GeForce RTX 6090", "NVIDIA RTX PRO 6000 Blackwell Workstation Edition" })
		Check(Dlss5RunsOn(card), std::string("it runs on ") + card);
	for(const char *card : { "NVIDIA GeForce RTX 4090", "NVIDIA GeForce RTX 3080 Ti", "NVIDIA GeForce GTX 1660", "NVIDIA RTX 5000 Ada Generation", "Quadro RTX 5000", "AMD Radeon RX 9070 XT", "Intel(R) Arc(TM) B580", "" })
		Check(!Dlss5RunsOn(card), std::string("it does not run on ") + card);

	wchar_t system[MAX_PATH] = {}, temporary[MAX_PATH] = {};
	GetSystemDirectoryW(system, MAX_PATH);
	GetTempPathW(MAX_PATH, temporary);
	Check(CheckDlss5File(std::filesystem::path(temporary) / L"distalink-no-such-file.dll").error == "missing", "a file that is not there");
	Check(CheckDlss5File(temporary).error == "missing", "a folder");
	// (signed, but another maker's and another library)
	Check(CheckDlss5File(std::filesystem::path(system) / L"d3d11.dll").error == "other", "another library");
	const std::filesystem::path text = std::filesystem::path(temporary) / L"distalink-check-dlss5.dll";
	std::ofstream(text, std::ios::binary) << "not a library";
	const std::string found = CheckDlss5File(text).error;
	std::error_code ec;
	std::filesystem::remove(text, ec);
	Check(found == "other", "a file that only has the name");

	// (the real one, and what a hand has changed in it, when a run is told where it is: it is
	// NVIDIA's and never in this repository)
	wchar_t given[MAX_PATH] = {};
	size_t length = 0;
	if(_wgetenv_s(&length, given, std::size(given), L"DISTALINK_DLSS5_FILE") != 0 || length < 2)
		return;
	const Dlss5File real = CheckDlss5File(given);
	Check(real.error.empty() && real.version >= Dlss5Version{ 310, 9, 0, 0 }, "NVIDIA's own file is taken: " + real.error);
	const std::filesystem::path changed = std::filesystem::path(temporary) / L"distalink-check-dlss5-changed.dll";
	std::filesystem::copy_file(given, changed, std::filesystem::copy_options::overwrite_existing);
	{
		std::fstream file(changed, std::ios::binary | std::ios::in | std::ios::out);
		file.seekp(200000000);
		file.put('x');
		file.put('y');
	}
	const std::string error = CheckDlss5File(changed).error;
	std::filesystem::remove(changed, ec);
	Check(error == "signature", "one byte changed, and it is refused: " + error);
}

} // namespace

int main()
{
	try
	{
		for(int ratio = 2; ratio <= 4; ratio++)
			CheckCadenceFound(ratio);
		CheckNoCadence();
		CheckCadenceHardCases();
		std::printf("Game cadence checks passed\n");
		CheckWatchRumble();
		CheckWatchSound();
		CheckWatchPicture();
		std::printf("Lookout checks passed\n");
		CheckRefreshClock();
		std::printf("Display clock checks passed\n");
		CheckOwnLateness();
		CheckHoldUps();
		CheckPilingUp();
		CheckDisplayPacing();
		std::printf("Display pacing checks passed\n");
		CheckNetworkPlan();
		CheckPairPace();
		CheckOwnPlan();
		CheckNetworkRest();
		std::printf("Network plan checks passed\n");
		CheckTimeline();
		std::printf("Frame generation timeline checks passed\n");
		CheckColorTables();
		std::printf("Colour table checks passed\n");
		CheckReflexWatch();
		std::printf("Reflex watch checks passed\n");
		CheckBackdrop();
		CheckSceneNames();
		CheckPictureFiles();
		std::printf("Pictures behind the interface checks passed\n");
		CheckCaptureChoice();
		CheckCaptureNames();
		CheckCapturePlaces();
		CheckCapturePixels();
		std::printf("Capture card checks passed\n");
		CheckDlss5();
		std::printf("DLSS 5 file checks passed\n");
		return 0;
	}
	catch(const std::exception &e)
	{
		std::fprintf(stderr, "Logic check failed: %s\n", e.what());
		return 1;
	}
}
