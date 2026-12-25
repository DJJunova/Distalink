#pragma once

namespace psr {

/// What there is time for between two pictures of the game, when NVIDIA's networks make the
/// pictures in between (see RendererPictures.cpp). Two things can be left out:
///  - the fine detail Distalink's own generator brings to each of them, which takes an estimate of
///    the motion once per picture of the game, and a drawing per picture made;
///  - the picture half-way between the two by the finest network, from which the others are made.
///
/// Nothing is guessed for long: what each thing takes is measured (milliseconds of the graphics
/// card), and a thing never measured is taken to be rather quick, so that it is tried once.
///
/// Plain logic, checked by tests/logic_check.cpp.
class NetworkPlan
{
public:
	/// 0: not measured yet.
	struct Costs
	{
		double enlarging = 0; // a picture of the stream brought to the window's size
		double motion = 0;    // Distalink's estimate of the motion, once per picture of the game
		double detail = 0;    // the fine detail, per picture made
		double network = 0;   // the network, per picture made
		double finest = 0;    // the finest one, for the picture half-way
	};

	/// gapMs: from one picture of the game to the next; pictures: how many go between them;
	/// halfWay: a picture half-way is wanted if there is time for it; motionAnyway: the motion is
	/// estimated for something else as well.
	void Decide(const Costs &costs, double gapMs, double pictures, bool halfWay, bool motionAnyway);
	void Reset() { *this = NetworkPlan(); }

	bool Detail() const { return detail_; }
	bool HalfWay() const { return halfWay_; }
	/// What the card is busy with for one picture of the game, with that much of it done.
	static double CostMs(const Costs &costs, double pictures, bool detail, bool halfWay, bool motionAnyway);

private:
	bool detail_ = false;
	bool halfWay_ = false;
};

} // namespace psr
