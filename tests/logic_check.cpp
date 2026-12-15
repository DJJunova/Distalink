// Checks, on made-up figures, the parts of Distalink that are plain logic and need neither a
// console nor a graphics card:
//  - the detector of the game's own cadence, which frame generation follows (render/Cadence);
//  - the lookout, which watches a stream nobody is looking at (app/StreamWatch);
//  - the pacer that shows each picture at a refresh of the display chosen for it (render/DisplayPacer);
//  - the watch kept on NVIDIA Reflex's wait, which must never hold the stream back (render/ReflexWatch).
// Built on demand: cmake --build <build folder> --target psr_logic_check
#include "app/StreamWatch.h"
#include "render/Cadence.h"
#include "render/DisplayPacer.h"
#include "render/RefreshClock.h"
#include "render/ReflexWatch.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <stdexcept>
#include <string>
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

	// What a picture still to be measured will be, counting on from a new one.
	for(int i = 0; i < ratio; i++)
		detector.Feed(game.Next().first);
	Check(detector.RepeatsSinceNew() == 0, what + ": the last picture fed should be a new one");
	const int none[8] = {};
	for(int ahead = 1; ahead <= 8; ahead++)
	{
		const bool isNew = ahead % ratio == 0;
		Check((detector.Predict(none, ahead) == Kind::New) == isNew, what + ": picture " + std::to_string(ahead) + " ahead announced as the wrong kind");
	}
	// A picture never seen right before it is counted in: the one after is one step further.
	const int one[1] = { 1 };
	Check((detector.Predict(one, 1) == Kind::New) == (2 % ratio == 0), what + ": a picture never seen is not counted");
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
	// A game at 45 pictures per second in a stream at 60: three new, one copy. Not
	// a cadence frame generation can follow.
	{
		CadenceDetector detector;
		Random random;
		for(int i = 0; i < 2000; i++)
		{
			detector.Feed(i % 4 == 3 ? random.Around(0.0001, 0.5) : random.Around(0.5, 0.2));
			Check(!detector.Locked(), "three pictures in four: taken for a cadence");
		}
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
	// ---- pictures that go with another (frame generation): the refresh asked for
	// when the picture is ready in time, handed over once the one before has gone
	// by; the next refresh when it is not
	{
		const Screen screen;
		DisplayPacer pacer;
		const DisplayPacer::Clock clock = screen.ClockAt(500000.0);
		const double latch = screen.Refresh(std::ceil((500000.0 - screen.offsetUs) / screen.periodUs) + 2.0);
		// (ready long before: kept until the refresh before has gone by)
		DisplayPacer::Plan plan = pacer.Follow(latch, static_cast<int64_t>(latch - 2.0 * screen.periodUs), clock);
		Check(plan.latchUs == latch && plan.held && !plan.late, "display: a following picture not given the refresh asked for");
		Check(static_cast<double>(plan.presentAtUs) > latch - screen.periodUs && static_cast<double>(plan.presentAtUs) < latch - screen.periodUs + 1100.0,
				"display: a following picture not handed over right after the refresh before its own");
		Check(static_cast<double>(plan.latestUs) < latch && static_cast<double>(plan.latestUs) > static_cast<double>(plan.presentAtUs), "display: no time left to hand a following picture over");
		// (ready within its time: at once)
		plan = pacer.Follow(latch, static_cast<int64_t>(latch - 2000.0), clock);
		Check(plan.latchUs == latch && !plan.held && plan.presentAtUs == static_cast<int64_t>(latch - 2000.0), "display: a following picture that is ready in time kept back");
		// (ready too late for it: the refresh after)
		plan = pacer.Follow(latch, static_cast<int64_t>(latch - 100.0), clock);
		Check(plan.late && std::fabs(plan.latchUs - (latch + screen.periodUs)) < 1.0, "display: a following picture that is late not moved to the next refresh");
		// (no refresh to follow, no clock: as soon as ready)
		plan = pacer.Follow(0.0, 123456, clock);
		Check(plan.presentAtUs == 123456 && plan.latchUs == 0.0, "display: a following picture kept back without a refresh to follow");
		DisplayPacer::Clock none = clock;
		none.valid = false;
		plan = pacer.Follow(latch, 123456, none);
		Check(plan.presentAtUs == 123456 && plan.latchUs == 0.0, "display: a following picture kept back without a clock");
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
		// (a picture that follows another: the same)
		const DisplayPacer::Clock clock = screen.ClockAt(ready);
		const double latch = screen.Refresh(std::ceil((ready - screen.offsetUs) / screen.periodUs) + 3.0);
		plan = third.Follow(latch, static_cast<int64_t>(ready), clock, static_cast<int64_t>(ready) + 2000);
		Check(plan.cut && plan.latchUs == 0.0 && plan.presentAtUs == static_cast<int64_t>(ready) + 2000, "display: a following picture waited for beyond the time the thread is needed");
		plan = third.Follow(latch, static_cast<int64_t>(ready), clock, static_cast<int64_t>(latch));
		Check(!plan.cut && plan.latchUs == latch, "display: a following picture not waited for although there was time");
		// (and a refresh sooner, as far as allowed, rather than not waited for at all)
		plan = third.Follow(latch, static_cast<int64_t>(ready), clock, static_cast<int64_t>(ready) + 6000, latch - 2.0 * screen.periodUs);
		Check(!plan.cut && std::fabs(plan.latchUs - (latch - screen.periodUs)) < 1.0 && static_cast<double>(plan.presentAtUs) <= ready + 6000.0,
				"display: a following picture not shown a refresh sooner when the thread is needed (" + std::to_string(plan.latchUs - latch) + ")");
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
	// ---- frame generation: one thread makes and shows the pictures of an interval,
	// the first one by the stream's rhythm, the others a set number of refreshes
	// after it; the next picture of the stream is taken when that is done. (A
	// picture that waits is pushed out by the one after it: lost.)
	struct Generated
	{
		double periodUs = 1.0e6 / 240.0;
		double fps = 59.94;
		double firstWorkUs = 3000.0; // from the stream's picture being taken to the first picture shown for it being made
		double nextWorkUs = 2000.0;  // from one picture to the next
		int count = 3000;
		bool bounded = true;    // no picture kept back once the next picture of the stream is due, a refresh lost to lateness won back
		/// More work on the first picture of interval i (the graphics card kept busy by something else).
		std::function<double(int)> moreWork;
	};
	struct Turns
	{
		int pairs = 0;
		int uneven = 0;              // stays that are not the interval's own pattern
		int lost = 0;                // pictures of the stream never shown
		double worstLateUs = 0.0;    // the longest a picture of the stream waited to be taken (after the warm-up)
		double lateAtEndUs = 0.0;    // ...and the last hundred of them, on average
		double lateBeforeUs = 0.0;   // ...and the most just before the card is kept busy again (picture 190 to 199 of every 300)
		uint64_t cut = 0;
		double fits = 0.0;
		std::vector<double> lateness;
	};
	const auto playGenerated = [](const Generated &given) {
		Screen screen;
		screen.periodUs = given.periodUs;
		DisplayPacer pacer;
		Random random;
		random.state = 4242;
		const double interval = 1.0e6 / given.fps;
		const double slot = interval / 2.0;
		// (the refreshes from the first picture to the second, as the renderer counts them)
		const double toLast = std::floor(slot / screen.periodUs + 0.45);
		// (what a whole interval makes: the second picture stays the rest)
		const double perInterval = interval / screen.periodUs;
		Turns result;
		std::vector<double> arrivals;
		for(int i = 0; i < given.count; i++)
			arrivals.push_back(50000.0 + i * interval + 500.0 * random.Next());
		double freeAt = 0.0;
		double lastShown = 0.0;
		uint32_t number = 0;
		for(int i = 0; i < given.count; i++)
		{
			// (the thread is still busy when the next one comes in: this one is never shown)
			if(i + 1 < given.count && arrivals[static_cast<size_t>(i) + 1] <= std::max(arrivals[static_cast<size_t>(i)], freeAt))
			{
				if(i >= kWarmUp)
					result.lost++;
				continue;
			}
			const double arrival = arrivals[static_cast<size_t>(i)];
			const double start = std::max(arrival, freeAt);
			if(i >= kWarmUp)
			{
				result.worstLateUs = std::max(result.worstLateUs, start - arrival);
				result.lateness.push_back(start - arrival);
				if(i % 300 >= 190 && i % 300 < 200)
					result.lateBeforeUs = std::max(result.lateBeforeUs, start - arrival);
			}
			const int64_t deadline = given.bounded ? static_cast<int64_t>(arrival + interval + DisplayPacer::Slack(screen.periodUs)) : 0;
			const double ready = start + given.firstWorkUs + 300.0 * random.Next() + (given.moreWork ? given.moreWork(i) : 0.0);
			DisplayPacer::Clock clock = screen.ClockAt(ready);
			const DisplayPacer::Plan first = pacer.Schedule(static_cast<int64_t>(ready), interval, clock, 2000.0, deadline, given.bounded ? start - arrival : 0.0);
			double at = static_cast<double>(first.presentAtUs) + (first.latestUs - first.presentAtUs >= 800 ? 300.0 : 40.0) * random.Next();
			double shown = std::max(screen.Shown(at), lastShown > 0.0 ? lastShown + screen.periodUs : 0.0);
			const uint32_t firstNumber = number++;
			pacer.Presented(firstNumber, static_cast<int64_t>(at));
			if(lastShown > 0.0 && i >= kWarmUp)
			{
				// (the second picture of the interval before stays what is left of that interval)
				const double stayed = std::round((shown - lastShown) / screen.periodUs);
				result.pairs++;
				if(stayed != std::floor(perInterval - toLast) && stayed != std::ceil(perInterval - toLast))
					result.uneven++;
			}
			const double firstShown = shown;
			lastShown = shown;
			const double readyNext = std::max(at, ready + given.nextWorkUs + 300.0 * random.Next());
			clock = screen.ClockAt(readyNext);
			DisplayPacer::Plan next;
			if(first.latchUs > 0.0)
				next = pacer.Follow(first.latchUs + toLast * screen.periodUs, static_cast<int64_t>(readyNext), clock, deadline, first.latchUs + screen.periodUs);
			else
			{
				// (no refresh for the first one: the second in its slot, as without the
				// pacer: counted from the beginning of the turn, the first one's slot being
				// what the first picture's work takes, as far as a slot is longer than a refresh)
				const double slotAt = std::max(readyNext, start + std::min(given.firstWorkUs, std::max(0.0, slot - screen.periodUs)) + slot);
				next = pacer.Follow(0.0, static_cast<int64_t>(given.bounded ? std::min(slotAt, std::max(static_cast<double>(deadline), readyNext)) : slotAt), clock);
			}
			at = static_cast<double>(next.presentAtUs) + (next.latestUs - next.presentAtUs >= 800 ? 300.0 : 40.0) * random.Next();
			shown = std::max(screen.Shown(at), lastShown + screen.periodUs);
			pacer.Shown(firstNumber, firstShown, screen.periodUs);
			const uint32_t nextNumber = number++;
			pacer.Presented(nextNumber, static_cast<int64_t>(at));
			if(i >= kWarmUp)
			{
				result.pairs++;
				if(std::round((shown - lastShown) / screen.periodUs) != toLast)
					result.uneven++;
			}
			pacer.Shown(nextNumber, shown, screen.periodUs);
			lastShown = shown;
			freeAt = at;
		}
		double sum = 0.0;
		const size_t last = std::min<size_t>(100, result.lateness.size());
		for(size_t i = result.lateness.size() - last; i < result.lateness.size(); i++)
			sum += result.lateness[i];
		result.lateAtEndUs = last > 0 ? sum / static_cast<double>(last) : 0.0;
		result.cut = pacer.GetFigures().cut;
		result.fits = pacer.WorkThatFits(interval, screen.periodUs, toLast);
		return result;
	};
	const auto tellGenerated = [](const char *what, const Turns &shown) {
		std::printf("  %-38s in step %5.2f %% uneven, %d lost, taken up to %.2f ms late (%.2f at the end), %d not waited for\n", what,
				100.0 * shown.uneven / std::max(1, shown.pairs), shown.lost, shown.worstLateUs / 1000.0, shown.lateAtEndUs / 1000.0, static_cast<int>(shown.cut));
	};
	const auto about = [](const Turns &shown) {
		return std::to_string(shown.uneven) + " of " + std::to_string(shown.pairs) + " uneven, " + std::to_string(shown.lost) + " lost, taken up to "
				+ std::to_string(static_cast<int>(shown.worstLateUs)) + " us late, " + std::to_string(shown.cut) + " not waited for";
	};
	// ---- x2 on a 240 Hz display, little work: every picture shown stays two
	// refreshes (three for one in 125: the stream is a hair slower than the display)
	{
		Generated generated;
		const Turns shown = playGenerated(generated);
		tellGenerated("frame generation x2 at 240 Hz", shown);
		Check(shown.fits > generated.firstWorkUs + 500.0, "generated: little work said not to fit (" + std::to_string(shown.fits) + ")");
		Check(shown.uneven < shown.pairs / 60, "generated: pictures uneven in step with the display (" + about(shown) + ")");
		Check(shown.lost == 0 && shown.cut == 0 && shown.worstLateUs < 300.0, "generated: little work, and the thread was late (" + about(shown) + ")");
	}
	// ---- the same with a long upscaling (8 ms before the first picture is made): a
	// turn ends after the next picture of the stream is due when its refresh is far,
	// by less than the next turn has to spare. Still even, nothing lost.
	{
		Generated generated;
		generated.firstWorkUs = 8000.0;
		const Turns shown = playGenerated(generated);
		tellGenerated("...with 8 ms of work first", shown);
		Check(shown.fits > generated.firstWorkUs + 500.0, "generated: 8 ms of work at 240 Hz said not to fit (" + std::to_string(shown.fits) + ")");
		Check(shown.uneven < shown.pairs / 40, "generated: uneven with a long upscaling (" + about(shown) + ")");
		Check(shown.lost == 0 && shown.cut == 0 && shown.worstLateUs < 2300.0, "generated: a long upscaling, and the thread fell behind (" + about(shown) + ")");
	}
	// ---- ...and the graphics card kept busy now and then (three pictures in a row
	// take 8 ms more, every five seconds): each time a picture or two shown late,
	// and the thread on time again within a few pictures. It used to stay a refresh
	// behind for each of them, for good.
	{
		Generated generated;
		generated.firstWorkUs = 8000.0;
		generated.moreWork = [](int i) { return i % 300 >= 200 && i % 300 < 203 ? 8000.0 : 0.0; };
		const Turns shown = playGenerated(generated);
		tellGenerated("...and a card busy now and then", shown);
		// (back on time well before the card is kept busy again; a turn that ends a
		// little late for a while, which costs nothing, is not behind)
		Check(shown.lateBeforeUs < 2300.0 && shown.worstLateUs < 12000.0, "generated: the thread stayed behind after the card was busy (" + about(shown) + ", "
				+ std::to_string(static_cast<int>(shown.lateBeforeUs)) + " us late before the next time)");
		Check(shown.lost <= 10 && shown.uneven < shown.pairs / 20, "generated: a card busy now and then costs too much (" + about(shown) + ")");
	}
	// ---- one picture that takes 3 ms more now and then: that one is late, and
	// nothing else
	{
		Generated generated;
		generated.firstWorkUs = 8000.0;
		generated.moreWork = [](int i) { return i % 100 == 50 ? 3000.0 : 0.0; };
		const Turns shown = playGenerated(generated);
		tellGenerated("...and one picture late now and then", shown);
		Check(shown.lost == 0 && shown.uneven < shown.pairs / 25, "generated: one late picture now and then costs too much (" + about(shown) + ")");
	}
	// ---- a 165 Hz display: an interval is 2.75 refreshes, of which two are to be
	// had. 8.5 ms of work fit...
	{
		Generated generated;
		generated.periodUs = 1.0e6 / 165.0;
		generated.firstWorkUs = 8500.0;
		const Turns shown = playGenerated(generated);
		tellGenerated("frame generation x2 at 165 Hz", shown);
		Check(shown.fits > generated.firstWorkUs + 500.0, "generated: 8.5 ms of work at 165 Hz said not to fit (" + std::to_string(shown.fits) + ")");
		Check(shown.uneven < shown.pairs / 40 && shown.lost == 0 && shown.cut == 0 && shown.worstLateUs < 1000.0, "generated: 165 Hz, work that fits, and not even (" + about(shown) + ")");
	}
	// ...11.5 ms do not: each turn would last three refreshes, 18 ms for an interval
	// of 16.7, and the thread would fall 1.5 ms further behind at every picture. The
	// renderer is told so and keeps its slots there; should it not, the thread still
	// does not fall behind (pictures are no longer waited for, which is not even).
	{
		Generated generated;
		generated.periodUs = 1.0e6 / 165.0;
		generated.firstWorkUs = 11500.0;
		const Turns shown = playGenerated(generated);
		tellGenerated("...with 11.5 ms of work first", shown);
		Check(shown.fits < generated.firstWorkUs - 500.0, "generated: 11.5 ms of work at 165 Hz said to fit (" + std::to_string(shown.fits) + ")");
		Check(shown.lateAtEndUs < 5300.0 && shown.lost <= shown.pairs / 100, "generated: work that does not fit, and the thread fell behind (" + about(shown) + ")");
		generated.bounded = false;
		const Turns unbounded = playGenerated(generated);
		Check(unbounded.lost > shown.lost + 20 || unbounded.lateAtEndUs > 8000.0, "generated: the test does not tell whether the thread falls behind (" + about(unbounded) + ")");
	}
	// ---- a stream a hair faster than the display, 8 ms of work: no backlog that grows
	{
		Generated generated;
		generated.fps = 60.03;
		generated.firstWorkUs = 8000.0;
		generated.count = 6000;
		const Turns shown = playGenerated(generated);
		tellGenerated("...a stream faster than the display", shown);
		Check(shown.worstLateUs < 1.0e6 / 240.0 - 500.0 + 300.0 && shown.lost == 0, "generated: a faster stream, and the thread fell behind (" + about(shown) + ")");
		// (the thread loses nine microseconds a turn on such a stream: one picture
		// shown a refresh sooner every few seconds wins them back, and that is all)
		Check(shown.uneven < shown.pairs / 40 && shown.cut < 60, "generated: uneven with a faster stream (" + about(shown) + ")");
		// (without those rules the thread loses those microseconds for good: a whole
		// picture behind after a minute, and then a picture of the stream lost)
		generated.bounded = false;
		const Turns unbounded = playGenerated(generated);
		Check(unbounded.worstLateUs > 8000.0 && unbounded.lost > 0, "generated: the test does not tell whether lateness adds up (" + about(unbounded) + ")");
	}
	// ---- what fits, in figures: whole refreshes (four at 240 Hz, two at 165 Hz), less
	// the refreshes to the last picture but one, the limits and half a millisecond
	{
		const DisplayPacer pacer;
		const double at240 = pacer.WorkThatFits(1.0e6 / 59.94, 1.0e6 / 240.0, 2.0);
		Check(std::fabs(at240 - (4.0e6 / 240.0 - 1.0e6 / 240.0 - 600.0 - 500.0 - 500.0)) < 1.0, "generated: what fits at 240 Hz is " + std::to_string(at240));
		const double at165 = pacer.WorkThatFits(1.0e6 / 59.94, 1.0e6 / 165.0, 1.0);
		Check(std::fabs(at165 - (2.0e6 / 165.0 - 600.0 - 500.0 - 500.0)) < 1.0, "generated: what fits at 165 Hz is " + std::to_string(at165));
		// (a stream a hair faster than four refreshes still has four)
		Check(std::fabs(pacer.WorkThatFits(1.0e6 / 60.03, 1.0e6 / 240.0, 2.0) - at240) < 1.0, "generated: a stream a hair faster than the display has a refresh fewer");
		Check(pacer.WorkThatFits(16683.0, 0.0, 2.0) == 0.0, "generated: something fits without a display period");
		// (how late a turn may end: nearly a refresh, 5 ms at most)
		Check(DisplayPacer::Slack(1.0e6 / 240.0) == 1.0e6 / 240.0 - 500.0 && DisplayPacer::Slack(1.0e6 / 60.0) == 5000.0 && DisplayPacer::Slack(0.0) == 2000.0,
				"generated: how late a turn may end is not what it should be");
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
		CheckDisplayPacing();
		std::printf("Display pacing checks passed\n");
		CheckReflexWatch();
		std::printf("Reflex watch checks passed\n");
		return 0;
	}
	catch(const std::exception &e)
	{
		std::fprintf(stderr, "Logic check failed: %s\n", e.what());
		return 1;
	}
}
