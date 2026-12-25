#pragma once

#include <cstdint>

namespace psr {

/// Something the graphics card is given to do when there is time for it, and spared otherwise.
///
/// What it takes is only known while it is done, and not once and for all: a card can be half
/// asleep, or busy with something else for a moment. So it is begun on a guess, measured, and given
/// up when that was too much; then tried again after a few seconds, and twice as long after each
/// time, or at once when the game gives more time for a picture than it did (a game at 30 whose
/// menus are at 60).
class Extra
{
public:
	void Reset() { *this = Extra(); }
	bool On() const { return on_; }
	/// It was begun just now: what it takes has to be measured anew.
	bool Begun() const { return begun_; }
	/// The share of the time there is the card may be busy for, all counted, with it done: less to
	/// begin it than to go on with it, or to come back to what went well with as much time.
	double Share(double gapMs) const;
	/// It went well the last time, for as long as it takes to say so.
	bool WentWell() const { return wellMs_ > 0.0; }
	/// fits: there is time for it, by what it was measured to take (known), or by a guess. Not known,
	/// it is left the time to show what it takes, unless the game gives less time for a picture now.
	bool Decide(bool fits, bool known, double gapMs, int64_t nowUs);
	/// It is of no use now, which says nothing of the time there is.
	void Stop() { on_ = begun_ = false; }

private:
	bool on_ = false;
	bool begun_ = false;
	int64_t triedUs_ = 0;    // when it was last begun
	int64_t shownUs_ = 0;    // when it last was known what it takes, or begun
	double shownMs_ = 0;     // the time there was for a picture then
	double wellMs_ = 0;      // ...and while it went well (0: it never did)
	int64_t againUs_ = 0;    // given up: not before then
	int64_t restUs_ = 0;
	double gaveUpMs_ = 0;    // the time there was for a picture then
};

/// How far apart the new pictures of the game come, counted in pictures of the stream: as a rule, and
/// how near for a game without a rule (45 pictures a second in a stream at 60 come now near, now
/// far). What there is no time for between the nearer ones is then left out for them all, or one
/// picture in two would be sharper than the next.
class PairPace
{
public:
	void Reset() { *this = PairPace(); }
	/// usual: what the delay is made for (MotionTimeline::GapInUse).
	void Add(int gap, int usual, int64_t nowUs);
	int Usual() const { return usual_; }
	/// The nearest that is common enough to be reckoned with; as a rule, the usual one.
	int Near() const { return near_; }
	bool Even() const { return near_ >= usual_; }

private:
	static constexpr int kMost = 6;
	double shares_[kMost + 1] = {}; // of the last pairs, by how far apart they were
	int usual_ = 1;
	int near_ = 1;
	int64_t commonUs_ = 0;          // when there last were enough of the nearest
};

/// What there is time for between two pictures of the game, when NVIDIA's networks make the
/// pictures in between (see RendererPictures.cpp). Two things can be left out:
///  - the fine detail Distalink's own generator brings to each of them, which takes an estimate of
///    the motion once per picture of the game, and a drawing per picture made;
///  - the picture half-way between the two by the finest network, from which the others are made: it
///    comes after the detail, which every picture has a use for.
///
/// Plain logic, checked by tests/logic_check.cpp.
class NetworkPlan
{
public:
	/// Milliseconds of the graphics card. 0: not measured yet.
	struct Costs
	{
		double enlarging = 0; // a picture of the stream brought to the window's size
		double motion = 0;    // Distalink's estimate of the motion, once per picture of the game
		double detail = 0;    // the fine detail, per picture made
		double network = 0;   // the network, per picture made
		double finest = 0;    // the finest one, for the picture half-way
	};

	/// gapMs: from one picture of the game to the next (see PairPace); pictures: how many go between
	/// them; halfWay: a picture half-way is wanted if there is time for it; motionAnyway: the motion
	/// is estimated for something else as well.
	void Decide(const Costs &costs, double gapMs, double pictures, bool halfWay, bool motionAnyway, int64_t nowUs);
	void Reset() { *this = NetworkPlan(); }

	bool Detail() const { return detail_.On(); }
	bool HalfWay() const { return halfWay_.On(); }
	/// What each takes has to be measured anew.
	bool DetailBegun() const { return detail_.Begun(); }
	bool HalfWayBegun() const { return halfWay_.Begun(); }
	/// What the card is busy with for one picture of the game, with that much of it done.
	static double CostMs(const Costs &costs, double pictures, bool detail, bool halfWay, bool motionAnyway);
	/// Is there time for that between two pictures nearer to each other than those it was decided on?
	static bool Fits(const Costs &costs, double gapMs, double pictures, bool detail, bool halfWay, bool motionAnyway);

private:
	Extra detail_;
	Extra halfWay_;
	Costs good_; // what each took when there last was time for it
};

/// The same for the pictures of Distalink's own generator: made small and finished from the real
/// ones (see PictureGuide), which is better and takes longer, or made at once at the full size.
/// Plain logic as well.
class OwnPlan
{
public:
	/// Milliseconds of the graphics card, 0: not measured yet.
	struct Costs
	{
		double enlarging = 0;
		double motion = 0;   // the motion, and all that is done once per picture of the game
		double atOnce = 0;   // a picture made at once
		double finished = 0; // one made small, then finished
	};
	void Decide(const Costs &costs, double gapMs, double pictures, int64_t nowUs);
	void Reset() { *this = OwnPlan(); }
	bool Finished() const { return finished_.On(); }
	/// What one of them takes has to be measured anew.
	bool FinishedBegun() const { return finished_.Begun(); }
	static double CostMs(const Costs &costs, double pictures, bool finished);
	static bool Fits(const Costs &costs, double gapMs, double pictures, bool finished);

private:
	Extra finished_;
	double good_ = 0; // what one took when there last was time for it
};

/// When a network that is long to load, and was given back for want of time, may be asked for again:
/// loading it holds the card up for a moment. After a minute, then twice as long each time; at once
/// when the game gives more time for a picture than it did when it was given back. Plain logic as well.
class NetworkRest
{
public:
	void Reset() { *this = NetworkRest(); }
	/// It was given back, for want of time between two pictures gapMs apart.
	void GivenBack(int64_t nowUs, double gapMs);
	/// It may be asked for.
	bool Allowed(int64_t nowUs, double gapMs);
	int64_t RestUs() const { return restUs_; }

private:
	int64_t againUs_ = 0;
	int64_t restUs_ = 0;
	int64_t backUs_ = 0;
	double gapMs_ = 0;
	bool resting_ = false;
};

} // namespace psr
