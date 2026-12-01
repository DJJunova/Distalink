#pragma once

#include <cstdint>
#include <vector>

namespace psr {

/// The mouse as the motion sensor of a controller: for the games that aim with
/// the controller's gyroscope, moving the mouse turns a controller nobody holds.
/// The aim then follows the hand, where the right stick goes through a dead
/// zone and the game's acceleration curve.
///
/// What a game reads is a speed of rotation, once per picture, and it takes that
/// speed to have lasted the whole picture. A movement of the mouse told as one
/// burst of speed would so be seen whole, twice or not at all, depending on
/// where the game's reading falls. Every movement is therefore told at an even
/// speed for the length of one picture of the game (`windowUs`): wherever the
/// reading falls, the speeds it sees add up to the angle the hand made.
///
/// The speeds given are held until the next call, whenever that comes: what was
/// really told of each movement is counted from the time each speed lasted, and
/// whatever was told too much or too little goes into the next movement. The
/// controller always ends up pointing exactly where the hand went.
///
/// The pretend controller stays level: the mouse turns it left and right
/// (its orientation follows) and its speed of rotation up and down is reported,
/// but it never tips over. A game that works out which way is "up" from the
/// controller (aim in the player's or the world's space) keeps seeing a
/// controller held flat, however far the mouse has gone up or down.
///
/// Not thread safe: one thread owns it.
class MouseGyro
{
public:
	struct Motion
	{
		/// Radians per second around the controller's own axes, as SDL reports a
		/// real one: x pitch (positive: nose up), y yaw (positive: to the left), z roll.
		float gyro[3] = { 0, 0, 0 };
		/// In g: a controller lying flat.
		float accel[3] = { 0, 1, 0 };
		/// x, y, z, w.
		float orient[4] = { 0, 0, 0, 1 };
	};

	/// Angle a controller turns for one count of the mouse at 100 % (radians):
	/// 0.022 degree, the step most shooters use for a mouse.
	static constexpr double kRadiansPerCount = 0.022 * 3.14159265358979323846 / 180.0;
	/// What the protocol can carry is 30 rad/s; a real DualSense stops at about 35.
	static constexpr double kMaxRate = 28.0;

	/// Back to a controller at rest, facing forward.
	void Reset();
	/// dx, dy: counts the mouse moved since the last call (right and down positive).
	/// windowUs: how long a movement is told for, one picture of the game.
	/// Returns true while there is motion left to tell (the caller keeps calling,
	/// every few milliseconds); the motion returned with false is a controller at rest.
	bool Update(double dx, double dy, int64_t nowUs, int sensitivityPercent, double windowUs, Motion &motion);

private:
	/// One movement being told: an angle, at an even speed, for one window.
	struct Step
	{
		double yaw = 0, pitch = 0;         // the angle to tell
		double toldYaw = 0, toldPitch = 0; // what the speeds given so far amount to
		double rateYaw = 0, ratePitch = 0; // the speed given at the last call
		double age = 0;                    // seconds
	};

	std::vector<Step> steps_;
	double pendingYaw_ = 0; // moved by the hand (or told too little), not handed out yet
	double pendingPitch_ = 0;
	double heading_ = 0;    // where the controller points: everything told so far
	int64_t lastUs_ = 0;
	double lastStep_ = 0.002; // seconds between the last two calls
};

} // namespace psr
