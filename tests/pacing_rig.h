#pragma once

/// What the renderer's thread does around the pacer, in simulated time: the pictures of a stream
/// come and wait for their turn (ArrivalPace), each is taken, worked on, given a refresh
/// (DisplayPacer), handed over or given up (Backlog), and shown by a display that refreshes at set
/// times and holds the thread when three wait. The classes are the program's own; what is copied
/// is how Renderer.cpp puts them together: SubmitFrame, TakeDueFrame, ShowPicture, TakeRoom,
/// WaitForRoom, Present and ReadDisplayClock. A change there belongs here too.

#include "render/ArrivalPace.h"
#include "render/DisplayPacer.h"
#include "render/RefreshClock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rig {

struct Chance
{
	uint64_t state = 88172645463325252ull;
	explicit Chance(uint64_t seed = 1)
	{
		state ^= seed * 0x9E3779B97F4A7C15ull;
		for(int i = 0; i < 8; i++)
			Next();
	}
	double Next() // 0 to 1
	{
		state ^= state << 13;
		state ^= state >> 7;
		state ^= state << 17;
		return static_cast<double>(state >> 11) / 9007199254740992.0;
	}
};

/// The display. Its rate may change on the way.
struct Display
{
	struct Part
	{
		double fromUs = 0;
		double hz = 60;
	};
	std::vector<Part> parts{ Part{} };
	double cutoffUs = 450;     // before a refresh: what comes later is for the next one
	double offsetUs = 1234;    // of the first refresh
	int depth = 1;             // refreshes from the one that takes a picture to the one it is on screen from (1: composed by Windows)
	double signalLateUs = 200; // the room announced that long after the refresh that takes the picture before
	std::vector<double> refreshes;

	const Part &At(double us) const
	{
		size_t part = 0;
		while(part + 1 < parts.size() && us >= parts[part + 1].fromUs)
			part++;
		return parts[part];
	}
	double PeriodAt(double us) const { return 1.0e6 / At(us).hz; }
	void Make(double untilUs)
	{
		refreshes.clear();
		for(double at = offsetUs; at < untilUs; at += PeriodAt(at))
			refreshes.push_back(at);
	}
	size_t FirstFrom(double us) const { return static_cast<size_t>(std::lower_bound(refreshes.begin(), refreshes.end(), us) - refreshes.begin()); }
	double Time(size_t refresh) const { return refreshes[std::min(refresh, refreshes.size() - 1)]; }
	/// As Windows gives it: whole figures (59 for 59.94).
	int WholeHz(double us) const
	{
		const double hz = At(us).hz;
		return hz > 59.9 && hz < 60.0 ? 59 : static_cast<int>(std::lround(hz));
	}
};

struct Case
{
	std::vector<double> arrivals;             // when each picture comes
	std::function<double(int, double)> work;  // picture i taken at t: how long until the graphics card has done with it
	Display display;
	int streamFps = 60;                       // as asked for
	std::string pacing = "auto";
	std::function<bool(double)> vsync;        // (none: on)
	bool rule = true;                         // pictures that pile up are given up
	double clockFrom = 0;                     // Windows says nothing of the refreshes before that
	std::function<bool(double)> losesSignal;  // (none: never) a presentation whose room is never given back
	std::function<bool(size_t, double)> missed; // (none: never) a refresh, its time: the desktop has nothing ready for it, and takes no picture
	uint64_t seed = 1;
	double reach = 0;                         // (0: what the renderer asks for) see DisplayPacer::SetReach
};

struct Shown
{
	int index = 0;
	double arrivalUs = 0, takenUs = 0, askedUs = 0, onScreenUs = 0;
	bool paced = false, waiting = false;
	double guardUs = 0;
};

enum class Fate { None, Shown, LeftInQueue, GivenUp };

struct Run
{
	std::vector<Shown> shown;
	std::vector<Fate> fate; // of each picture
	psr::DisplayPacer::Figures figures;
	uint64_t givenUp = 0;
};

inline Run Play(const Case &given)
{
	Run run;
	const int count = static_cast<int>(given.arrivals.size());
	run.fate.assign(static_cast<size_t>(count), Fate::None);
	const double endUs = (count > 0 ? given.arrivals.back() : 0.0) + 1.0e6;
	Display display = given.display;
	display.Make(endUs + 1.0e6);
	Chance chance(given.seed + 77);
	double now = 0.0;

	// ---- the pictures that wait for their turn (the thread of the network)
	struct Queued
	{
		int index;
		int64_t arrivalUs, dueUs;
	};
	std::deque<Queued> queue;
	psr::ArrivalPace pace;
	int next = 0;
	bool newestOnly = false;
	const auto arrive = [&](double upTo) {
		using Use = psr::ArrivalPace::Use;
		for(; next < count && given.arrivals[static_cast<size_t>(next)] <= upTo; next++)
		{
			const int64_t at = static_cast<int64_t>(given.arrivals[static_cast<size_t>(next)]);
			const psr::ArrivalPace::Turn turn = pace.Came(at, given.pacing == "latency" || newestOnly ? Use::Newest : given.pacing == "smooth" ? Use::Evenest : Use::Even);
			queue.push_back({ next, at, turn.dueUs });
			for(; queue.size() > turn.most; queue.pop_front())
				run.fate[static_cast<size_t>(queue.front().index)] = Fate::LeftInQueue;
		}
	};
	const auto goTo = [&](double until) {
		now = std::max(now, until);
		arrive(now);
	};

	// ---- the swap chain: three buffers, and one signal back for each picture handed over
	struct Handed
	{
		uint32_t number;
		double takenUs, onScreenUs;
	};
	std::vector<Handed> handed;
	size_t lastRefresh = 0;
	bool any = false;
	std::deque<double> signals{ -1.0 };
	bool roomTaken = false, presentedSinceWait = true;
	int extraSignals = 0;
	const auto signal = [&](double waitUs) {
		if(signals.empty() || signals.front() > now + waitUs)
		{
			goTo(now + waitUs);
			return false;
		}
		const double at = signals.front();
		signals.pop_front();
		goTo(at);
		return true;
	};
	const auto told = [&]() -> const Handed * { // the last one on screen
		for(size_t i = handed.size(); i-- > 0;)
		{
			if(handed[i].onScreenUs <= now)
				return &handed[i];
		}
		return nullptr;
	};
	const auto takeRoom = [&](double waitMs) {
		if(roomTaken)
			return true;
		while(signal(waitMs * 1000.0))
		{
			if(extraSignals == 0)
				return roomTaken = true;
			extraSignals--;
		}
		if(waitMs == 0.0 || !told() || told() != &handed.back())
			return false;
		signal(4000.0);
		extraSignals = 0;
		return roomTaken = true;
	};
	const auto present = [&](bool vsync, double doneUs) {
		// (two wait already: this one holds the thread until the first of them is taken)
		if(handed.size() >= 2 && handed[handed.size() - 2].takenUs > now)
			goTo(handed[handed.size() - 2].takenUs + 20.0);
		Handed one{ handed.empty() ? 1u : handed.back().number + 1u, 0.0, 0.0 };
		if(vsync)
		{
			size_t refresh = display.FirstFrom(std::max(now, doneUs) + display.cutoffUs);
			if(any)
				refresh = std::max(refresh, lastRefresh + 1);
			while(given.missed && given.missed(refresh, display.Time(refresh)))
				refresh++;
			lastRefresh = refresh;
			any = true;
			one.takenUs = display.Time(refresh);
			one.onScreenUs = display.Time(refresh + static_cast<size_t>(display.depth));
			signals.push_back(one.takenUs + display.signalLateUs);
		}
		else
		{
			one.takenUs = std::max(now, doneUs);
			one.onScreenUs = one.takenUs + 300.0;
			signals.push_back(display.Time(display.FirstFrom(now)) + display.signalLateUs);
		}
		handed.push_back(one);
		if(given.losesSignal && given.losesSignal(now) && !signals.empty())
			signals.pop_back();
		if(!std::exchange(roomTaken, false))
			extraSignals++;
		while(extraSignals > 0 && signal(0.0))
			extraSignals--;
		presentedSinceWait = true;
	};
	const auto longestForRoomMs = [](int hz) { return hz > 0 ? static_cast<double>(std::clamp(1500 / hz, 25, 100)) : 25.0; };

	// ---- the renderer's thread
	psr::DisplayPacer pacer;
	psr::Backlog backlog;
	psr::RefreshClock refreshClock;
	refreshClock.Reset(0.0);
	int paceMode = 0, clockMissing = 0, paceDisplayHz = 0;
	int64_t paceRetryUs = 0;
	while(now < endUs)
	{
		arrive(now);
		if(queue.empty())
		{
			if(next >= count)
				break;
			goTo(given.arrivals[static_cast<size_t>(next)] + 15.0);
			continue;
		}
		if(const int64_t left = queue.front().dueUs - static_cast<int64_t>(now); left > 700)
		{
			// (another picture that comes ends the wait, too)
			double until = now + static_cast<double>(std::max<int64_t>(1, left / 1000)) * 1000.0 + 100.0 * chance.Next();
			if(next < count)
				until = std::min(until, std::max(now + 1.0, given.arrivals[static_cast<size_t>(next)] + 15.0));
			goTo(until);
			continue;
		}
		const bool vsync = given.vsync ? given.vsync(now) : true;
		const int displayHz = display.WholeHz(now);
		if(vsync && presentedSinceWait && paceMode != 1)
		{
			takeRoom(longestForRoomMs(displayHz));
			presentedSinceWait = false;
			if(queue.empty())
				continue;
		}
		const Queued frame = queue.front();
		queue.pop_front();
		const double begun = now;
		const int64_t entered = static_cast<int64_t>(now);
		const double workUs = given.work(frame.index, now), doneUs = now + workUs;
		double intervalUs = pace.IntervalUs();
		goTo(now + std::min(workUs * 0.3, 1000.0)); // (what the processor does of it)

		const bool evenPace = given.pacing != "latency";
		intervalUs = pacer.Steady(pace.Measured() ? intervalUs : 0.0, given.streamFps > 0 ? 1.0e6 / given.streamFps : intervalUs);
		const double capUs = evenPace ? std::max(2000.0, intervalUs * 0.75) : 2000.0;
		pacer.SetReach(given.reach > 0.0 ? given.reach : psr::DisplayPacer::ReachFor(given.pacing, displayHz > 0 ? 1.0e6 / displayHz : 0.0, intervalUs));
		const double lateUs = static_cast<double>(std::max<int64_t>(0, entered - frame.dueUs));
		const int64_t limitUs = frame.dueUs + static_cast<int64_t>(intervalUs + psr::DisplayPacer::Slack(displayHz > 0 ? 1.0e6 / displayHz : 0.0));
		const auto restart = [&](int mode) {
			pacer.Restart();
			paceMode = mode;
		};
		const bool anotherDisplay = displayHz != std::exchange(paceDisplayHz, displayHz);
		if(anotherDisplay)
			backlog.Reset();
		if(pacer.Off() && (anotherDisplay || (paceRetryUs != 0 && now >= static_cast<double>(paceRetryUs))))
		{
			paceRetryUs = 0;
			restart(0);
		}
		const bool refreshPace = vsync && !pacer.Off(), freePace = !refreshPace && evenPace;
		psr::DisplayPacer::Clock clock;
		if(refreshPace)
		{
			const double nominalUs = displayHz > 0 ? 1.0e6 / displayHz : 0.0;
			if(nominalUs != refreshClock.NominalUs())
				refreshClock.Reset(nominalUs);
			const Handed *last = now >= given.clockFrom ? told() : nullptr;
			if(!last)
			{
				refreshClock.Reset(nominalUs);
				clockMissing++;
			}
			else
			{
				refreshClock.Read(last->onScreenUs);
				if(!refreshClock.Valid() || now - last->onScreenUs > 500000.0)
					clockMissing++;
				else
				{
					clockMissing = 0;
					clock.refreshUs = refreshClock.RefreshUs();
					clock.periodUs = refreshClock.PeriodUs();
					clock.valid = true;
					const double off = refreshClock.OffGrid(last->onScreenUs);
					pacer.Shown(last->number, off >= -200.0 ? refreshClock.Snap(last->onScreenUs) : last->onScreenUs, clock.periodUs, std::fabs(off) <= 200.0);
				}
			}
		}
		clock.free = freePace;
		const bool slowDisplay = vsync && pacer.TooSlow(clock.valid ? clock.periodUs : displayHz > 0 ? 1.0e6 / displayHz : 0.0, intervalUs);
		const bool paced = (refreshPace || freePace) && !slowDisplay && (clock.free || clock.valid || clockMissing < 120);
		if(paced && paceMode != 1)
			restart(1);
		else if(!paced && paceMode != 0 && !pacer.Off())
			restart(0);
		if(!paced && vsync && presentedSinceWait)
		{
			takeRoom(longestForRoomMs(displayHz));
			presentedSinceWait = false;
		}
		psr::DisplayPacer::Plan plan;
		if(paced)
		{
			goTo(doneUs);
			const int64_t done = static_cast<int64_t>(now);
			plan = pacer.Schedule(std::max(done, frame.dueUs), intervalUs, clock, capUs, limitUs, lateUs, static_cast<double>(done - entered));
			if(pacer.TakeGaveUp())
				paceRetryUs = done + 120000000;
			const double exactUs = plan.latestUs - plan.presentAtUs >= 800 ? 300.0 : 20.0;
			goTo(static_cast<double>(plan.presentAtUs) + (static_cast<double>(plan.presentAtUs) > now ? exactUs * chance.Next() : 5.0));
		}
		newestOnly = slowDisplay || (paced ? pacer.Overloaded() : vsync && psr::DisplayPacer::AsFast(displayHz > 0 ? 1.0e6 / displayHz : 0.0, intervalUs));
		int inFront = 0;
		if(paced && vsync)
		{
			const bool justRefreshed = plan.latchUs > 0.0 && now - (plan.latchUs - clock.periodUs) < 2000.0;
			const double at = now, spareMs = (static_cast<double>(plan.latestUs) - now) / 1000.0 - 1.0;
			inFront = takeRoom(justRefreshed && backlog.Near() ? std::floor(std::clamp(spareMs, 0.0, 5.0)) : 0.0) ? 0 : extraSignals + 1;
			if(given.rule && backlog.GiveUp(inFront, at, clock))
			{
				run.fate[static_cast<size_t>(frame.index)] = Fate::GivenUp;
				continue;
			}
		}
		Shown one;
		one.index = frame.index;
		one.arrivalUs = given.arrivals[static_cast<size_t>(frame.index)];
		one.takenUs = begun;
		one.askedUs = now;
		one.paced = paced;
		one.waiting = inFront > 0;
		present(vsync, doneUs);
		one.onScreenUs = handed.back().onScreenUs;
		if(paced && inFront == 0)
			pacer.Presented(handed.back().number, static_cast<int64_t>(one.askedUs));
		one.guardUs = pacer.GetFigures().guardUs;
		run.shown.push_back(one);
		run.fate[static_cast<size_t>(frame.index)] = Fate::Shown;
		goTo(now + 60.0);
	}
	run.figures = pacer.GetFigures();
	run.givenUp = backlog.Count();
	return run;
}

/// What came of the pictures that arrived between two instants.
struct Window
{
	double delayMs = 0;   // from their arrival to the screen
	double uneven = 0;    // share of them that stayed another number of refreshes than the others (or the next one, where the display is no multiple)
	double perSecond = 0;
	double waitedMs = 0;  // for the thread
	int lost = 0;         // never shown
	int shown = 0;
	double guardUs = 0;   // the pacer's limit before a refresh, at the furthest
};

inline Window Look(const Case &given, const Run &run, double fromUs, double toUs)
{
	Window seen;
	std::vector<double> stays;
	double first = 0, last = 0;
	for(const Shown &picture : run.shown)
	{
		if(picture.arrivalUs < fromUs || picture.arrivalUs >= toUs)
			continue;
		seen.delayMs += (picture.onScreenUs - picture.arrivalUs) / 1000.0;
		seen.waitedMs += (picture.takenUs - picture.arrivalUs) / 1000.0;
		seen.guardUs = std::max(seen.guardUs, picture.guardUs);
		if(seen.shown++ == 0)
			first = picture.onScreenUs;
		else
			stays.push_back((picture.onScreenUs - last) / given.display.PeriodAt(picture.onScreenUs - 1.0));
		last = picture.onScreenUs;
	}
	for(size_t i = 0; i < given.arrivals.size(); i++)
	{
		if(given.arrivals[i] >= fromUs && given.arrivals[i] < toUs && run.fate[i] != Fate::Shown)
			seen.lost++;
	}
	if(seen.shown > 0)
	{
		seen.delayMs /= seen.shown;
		seen.waitedMs /= seen.shown;
	}
	if(!stays.empty())
	{
		double mean = 0;
		for(const double stay : stays)
			mean += stay / static_cast<double>(stays.size());
		const bool whole = std::fabs(mean - std::round(mean)) < 0.08;
		const long least = whole ? std::lround(mean) : static_cast<long>(mean);
		int off = 0;
		for(const double stay : stays)
			off += std::lround(stay) == least || (!whole && std::lround(stay) == least + 1) ? 0 : 1;
		seen.uneven = static_cast<double>(off) / static_cast<double>(stays.size());
		seen.perSecond = last > first ? static_cast<double>(stays.size()) * 1.0e6 / (last - first) : 0.0;
	}
	return seen;
}

inline std::string Tell(const Window &seen)
{
	char text[200];
	std::snprintf(text, sizeof(text), "%.2f ms from arrival to screen, %.2f per second, %.2f %% uneven, %.2f ms waiting for the thread, %d never shown", seen.delayMs, seen.perSecond, 100.0 * seen.uneven, seen.waitedMs, seen.lost);
	return text;
}

/// A hold-up of the network: nothing comes from an instant on, then all of it at once.
struct HoldUp
{
	double fromUs = 0;
	double lengthUs = 0;
};

/// When the pictures of a stream come: each late by up to spreadUs, and what hold-ups do to them.
inline std::vector<double> Stream(double fps, double seconds, double spreadUs, uint64_t seed, const std::vector<HoldUp> &holdUps = {})
{
	Chance chance(seed);
	std::vector<double> arrivals;
	double last = 0;
	for(int i = 0; i < static_cast<int>(fps * seconds); i++)
	{
		const double sent = 50000.0 + i * 1.0e6 / fps;
		double came = sent + spreadUs * chance.Next();
		for(const HoldUp &one : holdUps)
		{
			if(sent >= one.fromUs && sent < one.fromUs + one.lengthUs)
				came = std::max(came, one.fromUs + one.lengthUs + 200.0 * chance.Next());
		}
		last = std::max(last + 30.0, came);
		arrivals.push_back(last);
	}
	return arrivals;
}

} // namespace rig
