#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>

namespace psr {

/// Gives each picture of a stream a refresh of the display, and says when to hand
/// it to Windows so that it is shown at that one.
///
/// A display shows a new picture only when it refreshes (every 4.2 ms at 240 Hz,
/// every 16.7 ms at 60 Hz). Some time before each refresh, Windows settles what it
/// will show: what the programs have handed over and the graphics card has
/// finished by then. A picture handed over "as soon as it is ready" therefore
/// goes to one refresh or to the next for a few tenths of a millisecond. When the
/// pictures of a stream become ready around that moment, some make it and some
/// do not: pictures that should each stay four refreshes on the screen stay
/// three, then five, then four... which the eye takes for a stream that stutters,
/// although every picture came and none was lost. The longer the work done on a
/// picture, the less regular the instant it ends, and the more often this
/// happens (measured on a 240 Hz display with a console's 59.94 pictures per
/// second: one picture in twenty-five with the Lanczos filter, one in ten with
/// DLSS; with frame generation at x2, one in seven and four in ten).
///
/// So each picture is handed over for one refresh, chosen from the rhythm of the
/// stream rather than left to the picture's own luck:
///
///  - the stream's rhythm is a line: the straight one that fits best when the
///    last pictures were ready. A picture is ready a little before or after its
///    place on that line; where nine in ten of the last ones were says how much
///    room the line needs (not the latest of them: the graphics card is kept busy
///    by another program now and then, and that room would delay every picture
///    for the sake of one in fifty);
///  - the refresh a picture is meant for is the first one the line, with that
///    room, reaches early enough. The picture is handed over once the refresh
///    before it has gone by, so that it can only be part of its own, and as
///    early as that allows: Windows then has the most time to compose it;
///  - the stream and the display never run at exactly the same pace, so the line
///    slowly passes from one refresh to the next. It does so once: a refresh that
///    was given up is not taken back until the line is clearly before it again.
///    (A console's stream on a 240 Hz display: four refreshes a picture, five for
///    one picture in 250. That one is in the nature of things.)
///
/// The cost is the room: the stream's own irregularity (well under a millisecond
/// on a wired network), never more than `cap`. A picture that comes later than
/// that is shown at the first refresh it is in time for, as all of them were
/// before; one that comes so early that it would wait for more than twice that
/// room goes at once. On a link where pictures commonly come milliseconds apart
/// (a wireless one), the line is drawn through all of them all the same: only a
/// picture that is far from what that irregularity explains (a network hiccup, a
/// picture lost before it) is left out of it.
///
/// Afterwards the swap chain's statistics tell at which refresh a presentation
/// was really shown (see Shown). They are the proof, kept as figures for the log,
/// and the correction. How long before a refresh Windows settles it is not a
/// fixed time: it takes what it thinks it needs, more when the desktop is busy.
/// The two limits of the time in which a presentation goes to one refresh and no
/// other follow what is seen: further when presentations made near one prove it
/// too short; back again when nothing does any more, a little at first, then
/// twice as much each time that went well (a desktop that was busy is quiet
/// again: within a minute), and little again, after twice as long, when it did
/// not (a desktop that stays busy). A whole stretch of pictures shown a refresh
/// later than meant is something else (Windows itself running late): they still
/// follow each other evenly, and the limits are left alone. And the whole thing
/// is given up for the stream when the display does not show pictures by its
/// clock at all (a variable refresh rate).
///
/// Not thread safe: one thread owns it.
class DisplayPacer
{
public:
	/// The display's refreshes, in microseconds of the system's counter.
	struct Clock
	{
		double refreshUs = 0; // when one of them began (any of them, a recent one)
		double periodUs = 0;  // from one to the next
		bool valid = false;
		/// There is no refresh to aim at (V-Sync off, or a display that refreshes when it
		/// is given a picture): pictures are only given even times, those of the stream's
		/// rhythm with the room it needs.
		bool free = false;
	};

	struct Plan
	{
		int64_t presentAtUs = 0; // when to hand the picture over (never before it is ready)
		/// ...and until when it still goes to the same refresh: how exact the wait
		/// for that instant has to be (0: no refresh chosen).
		int64_t latestUs = 0;
		/// The refresh whose content it is meant to be part of; 0: none was chosen,
		/// the picture goes as soon as possible.
		double latchUs = 0;
		bool held = false; // kept back to be shown at its refresh
		bool late = false; // came too late for the refresh the stream's rhythm gave it
		bool cut = false;  // not waited for: the next picture of the stream was due first
	};

	/// Development aid: other limits for a test run (0: the usual one).
	struct Tuning
	{
		double guardUs = 0;
		double afterUs = 0;
		double keepUs = 0;
		double stickUs = 0;
	};

	struct Figures
	{
		uint64_t pictures = 0;
		uint64_t held = 0;
		uint64_t late = 0;
		uint64_t cut = 0; // not waited for, or shown a refresh sooner than their place: the next picture of the stream was due
		/// Presentations whose refresh the statistics told, and those shown at a
		/// later / an earlier refresh than the one they were meant for.
		uint64_t checked = 0;
		uint64_t missed = 0;
		uint64_t early = 0;
		/// How many refreshes pictures stayed on screen, by the statistics, for those
		/// they tell it of: two presentations that follow each other (index:
		/// refreshes, the last one: that many or more).
		uint64_t stayed[13] = {};
		/// Times the stream's rhythm was taken anew: after a pause, or when what came
		/// no longer followed from what was.
		uint64_t anew = 0;
		double roomUs = 0;  // the room the stream's irregularity takes right now
		double guardUs = 0; // the limits in use
		double afterUs = 0;
	};

	DisplayPacer();
	/// How many pictures out of all must find the room they need (nine in ten unless
	/// told otherwise): the more of them, the evener the stream and the longer every
	/// picture waits. The room follows what the stream itself needs either way: a
	/// regular one gets next to none, whatever is asked for here. Kept by Reset and
	/// Restart.
	void SetReach(double share);
	/// ...for each of the ways to show them the settings offer ("latency", "auto", "smooth"). On a
	/// display about as fast as the stream, a picture that misses its refresh is not shown a
	/// little later than the others: there is no refresh for it, and it, or one of the next ones,
	/// is missing (see Backlog). More of them are to find their place there.
	static double ReachFor(std::string_view pacing, double periodUs, double intervalUs);
	/// A display about as fast as the stream, no more.
	static bool AsFast(double periodUs, double intervalUs) { return periodUs > intervalUs * 0.9; }
	/// A stream begins: nothing is known of its rhythm, nor of the display.
	void Reset();
	/// The pictures are shown another way from now on (frame generation switched on
	/// or off, a new try after the display was given up): their rhythm starts from
	/// nothing. What was learnt of the display (its limits, its usual number of
	/// refreshes) and the figures are kept.
	void Restart();
	void SetTuning(const Tuning &tuning);

	/// How long after the next picture of the stream is due a turn may still end
	/// (see the deadline of Schedule): nearly a refresh, which is how late a turn
	/// ends at most when the work fits; 5 ms at most.
	static double Slack(double periodUs);
	/// Told of each picture first: the stream's interval without its accidents. measuredUs: as the
	/// caller measures it over the last half second, which pictures that come in a bunch (after a
	/// hold-up, at the very beginning) make far too short for as long; 0 while it has nothing to
	/// measure. askedUs: what was asked of the console, which holds until enough of them came.
	double Steady(double measuredUs, double askedUs);
	/// Whether the display shows fewer pictures than the stream brings (30 or 50 Hz). There is
	/// then no refresh to choose for each, only the newest one to show. (One that is hardly
	/// slower counts as fast enough: see Backlog.)
	bool TooSlow(double periodUs, double intervalUs);
	/// The work on a picture takes longer than the stream gives: some are left out whatever is
	/// done, and those that wait for their turn do so for nothing.
	bool Overloaded() const { return overloaded_; }

	/// readyUs: the picture is drawn, the graphics card has finished it and its own
	/// time has come; it is now. intervalUs: the stream's cadence. capUs: the most
	/// room the stream's irregularity may be given. deadlineUs: when the thread that
	/// shows the pictures is needed for the next picture of the stream (0: no such
	/// time): a picture whose time to be handed over begins later is handed over
	/// then, for whichever refresh takes it (a turn may begin late by the room the rhythm is
	/// given, and still end in time for its own refresh). One thread shows the pictures: kept
	/// waiting for a refresh beyond that, it takes the next picture late, hands that
	/// one over later still, and never makes up for it. lateUs: how long after it
	/// could have this turn began (the thread was still busy with the pictures
	/// before): when that lateness costs the picture a refresh, a few turns in a
	/// row, the refresh is won back (a picture is shown a refresh sooner, once)
	/// rather than left lost for as long as the stream and the display keep the same
	/// pace, which can be an hour.
	/// workUs: from the moment this turn began to readyUs (0: not told; see Overloaded).
	Plan Schedule(int64_t readyUs, double intervalUs, const Clock &clock, double capUs, int64_t deadlineUs = 0, double lateUs = 0, double workUs = 0);
	/// The presentation of the picture last scheduled was made: its number in the
	/// swap chain, and when it was asked for.
	void Presented(uint32_t number, int64_t askedUs);
	/// The swap chain's statistics: presentation `number` was on screen from shownUs
	/// on. onGrid: that is the beginning of one of the display's refreshes. Now and
	/// then it is not (measured on Windows 11: a few pictures in a row put on screen
	/// at once, or in the middle of a refresh, when Windows changes the way it shows
	/// the window): such a presentation says how long the picture before it stayed,
	/// and nothing about the limits.
	void Shown(uint32_t number, double shownUs, double periodUs, bool onGrid = true);

	const Figures &GetFigures() const { return figures_; }
	/// The display does not follow its clock: pictures go as soon as possible.
	bool Off() const { return off_; }
	/// true once when that was found out (to tell the log).
	bool TakeGaveUp();

private:
	void Behind();
	/// The line is drawn anew, from the pictures to come.
	void NewLine();

	struct Sent
	{
		uint32_t number = 0;
		double latchUs = 0;
		double askedUs = 0;
		bool held = false; // handed over at the very start of its time (kept back until then, or ready just then)
	};

	// ---- the stream's rhythm
	struct Sample
	{
		double index = 0;   // the picture's number in the stream (those never seen counted)
		double readyUs = 0; // when it was ready
	};
	bool started_ = false;
	int sincePause_ = 0; // pictures since the line was begun after a pause
	std::deque<Sample> samples_; // the last pictures, stray ones left out: the line is drawn through them
	double reach_ = 0;             // (see SetReach)
	std::deque<double> lateness_;  // how long after its place on the line each of the last pictures was ready (this line: it goes with it)
	double workUs_ = 0;            // the work on a picture lately (0: not known)
	bool overloaded_ = false;
	bool tooSlow_ = false; // (see TooSlow)
	std::deque<double> intervals_; // the stream's, as measured at each of the last pictures (see Steady)
	double steadyUs_ = 0;
	double index_ = 0;
	double lastReady_ = 0;
	int costlyTurns_ = 0;  // turns in a row whose lateness cost their picture a refresh
	bool catchUp_ = false; // the pictures that go with the one last scheduled are shown a refresh sooner
	int strays_ = 0;       // stray pictures in a row
	int alike_ = 0;        // ...of which the last ones strayed alike (0: the last one is the first of its kind)
	double lastStray_ = 0;
	bool past_ = false; // the line was last seen just past a refresh's limit (see Schedule)

	// ---- what was handed over, until the statistics tell where it went
	bool pending_ = false;
	double pendingLatchUs_ = 0;
	bool pendingHeld_ = false;
	std::deque<Sent> sent_;
	bool haveShown_ = false;
	uint32_t shownNumber_ = 0;
	double shownUs_ = 0;
	/// Last checks of presentations handed over at the start of their time: refreshes
	/// from the one each was meant for to the one it was shown at.
	std::deque<int> depths_;
	int depth_ = 1;          // the usual number of them
	bool depthKnown_ = false;
	int heldRunDepth_ = 0;   // what the last presentations handed over at the start of their time agree on,
	int heldRunLength_ = 0;  // and how many of them in a row
	int anyRunDepth_ = 0;    // the same for all presentations,
	int anyRunLength_ = 0;
	int otherRunDepth_ = 0;  // and for those handed over later in their time, with none of the first kind in between
	int otherRunLength_ = 0;
	bool heldAsMeant_ = true; // the last presentation handed over at the start of its time was shown as meant
	int earlyHeld_ = 0;       // those shown earlier than meant since the last one shown as meant
	int sinceMissed_ = 0;     // checks since a presentation last said a limit was too short
	int sinceEarly_ = 0;

	/// One of the two limits of the time in which a presentation goes to one refresh
	/// and no other: moved further when presentations prove it too short, back
	/// when nothing does any more.
	struct Limit
	{
		double us = 0;     // the limit in use
		double baseUs = 0; // where it starts from, and never goes below
		double mostUs = 0;
		double backUs = 0;  // what is taken off it next
		int wait = 0;       // ...after this many checks without anything proving it too short
		int quiet = 0;      // checks since it last moved
		bool tried = false; // its last move was something taken off
		bool doubt = false; // one presentation said it may be too short as it is

		void Set(double base, double most);
		/// Proven too short: as far as `to` at least.
		void Further(double to);
		/// Moved for nothing: back to `to`.
		void Back(double to);
		/// A presentation was checked.
		void Checked();
	};
	/// Before a refresh: what is handed over later than this is for the next one.
	/// One for each way to the display, which Windows changes as it sees fit, for
	/// minutes or for a second (measured on Windows 11, the desktop busy): straight
	/// to it (on screen at the very refresh meant, taken until next to the last
	/// moment), or composed with the desktop (a refresh later, and settled up to a
	/// millisecond and a half before when the desktop is busy). What one needs
	/// would cost the other delay for nothing.
	Limit guards_[2];
	Limit &Guard();
	Limit after_; // after a refresh: what is handed over sooner may still be part of it
	double guardAsMeantUs_ = 0; // the first of them when a presentation was last shown as meant

	double keepUs_ = 0;
	double stickUs_ = 0;
	bool off_ = false;
	bool gaveUp_ = false;
	Figures figures_;
};

/// Pictures that pile up in front of the display. It shows one per refresh: when it is only about
/// as fast as the stream (60 Hz), those that come at once after a hold-up of the network wait one
/// behind the other, and so do all that follow. Nothing makes up for it: the delay would stay for
/// as long as the stream lasts. A picture is then given up, and the next ones come a refresh sooner.
class Backlog
{
public:
	void Reset();
	/// A picture is about to be handed over. inFront: how many of those before it the display has
	/// not taken yet (none, but for a few pictures at most). clock: the display's refreshes.
	/// true: give this one up.
	bool GiveUp(int inFront, double nowUs, const DisplayPacer::Clock &clock);
	/// The next picture may be given up: worth making sure of how many are in front of it.
	bool Near() const;
	uint64_t Count() const { return count_; }

private:
	int row_ = 0;        // pictures in a row that found others in front of them
	double givenUs_ = 0; // when the picture before this one was given up (0: it was not)
	int givenFront_ = 0; // how many were in front of it
	int vain_ = 0;       // given up in a row without fewer of them in front of the next picture
	double restUs_ = 0;
	double againUs_ = 0;
	uint64_t count_ = 0;
};

} // namespace psr
