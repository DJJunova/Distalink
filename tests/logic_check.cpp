// Checks, on made-up figures, the parts of Distalink that are plain logic and need neither a
// console nor a graphics card:
//  - the detector of the game's own cadence, which frame generation follows (render/Cadence);
//  - the lookout, which watches a stream nobody is looking at (app/StreamWatch).
// Built on demand: cmake --build <build folder> --target psr_logic_check
#include "app/StreamWatch.h"
#include "render/Cadence.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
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
		return 0;
	}
	catch(const std::exception &e)
	{
		std::fprintf(stderr, "Logic check failed: %s\n", e.what());
		return 1;
	}
}
