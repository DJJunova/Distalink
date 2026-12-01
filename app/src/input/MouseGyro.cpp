#include "input/MouseGyro.h"

#include <algorithm>
#include <cmath>

namespace psr {

namespace {

constexpr double kPi = 3.14159265358979323846;
/// A hand cannot be this far ahead of the controller for long: what is beyond is dropped.
constexpr double kMaxPending = 4.0 * kPi;
/// An angle below this is nothing (a ten-thousandth of a count of the mouse).
constexpr double kNothing = 1.0e-8;

} // namespace

void MouseGyro::Reset()
{
	steps_.clear();
	pendingYaw_ = pendingPitch_ = 0;
	heading_ = 0;
	lastUs_ = 0;
	lastStep_ = 0.002;
}

bool MouseGyro::Update(double dx, double dy, int64_t nowUs, int sensitivityPercent, double windowUs, Motion &motion)
{
	const double window = std::clamp(windowUs, 4000.0, 100000.0) / 1.0e6;
	const double scale = kRadiansPerCount * static_cast<double>(std::clamp(sensitivityPercent, 1, 1000)) / 100.0;

	// ---- what the speeds given at the last call amount to, for the time they lasted
	const double elapsed = lastUs_ == 0 ? 0.0 : std::clamp(static_cast<double>(nowUs - lastUs_) / 1.0e6, 0.0, 0.05);
	lastUs_ = nowUs;
	if(elapsed > 0.0 && !steps_.empty())
		lastStep_ = std::clamp(elapsed, 0.0005, 0.008);
	for(Step &step : steps_)
	{
		step.toldYaw += step.rateYaw * elapsed;
		step.toldPitch += step.ratePitch * elapsed;
		step.age += elapsed;
		heading_ += step.rateYaw * elapsed;
	}
	if(heading_ > kPi || heading_ < -kPi)
		heading_ = std::remainder(heading_, 2.0 * kPi);

	// ---- the movements whose time is up: told too much or too little of one
	// (its last speed lasted longer or shorter than foreseen) goes into the next
	for(size_t i = 0; i < steps_.size();)
	{
		const Step &step = steps_[i];
		if(step.age < window - 1.0e-9)
		{
			i++;
			continue;
		}
		pendingYaw_ += step.yaw - step.toldYaw;
		pendingPitch_ += step.pitch - step.toldPitch;
		steps_.erase(steps_.begin() + static_cast<ptrdiff_t>(i));
	}

	// ---- what the hand did since the last call
	// Mouse to the right: the controller turns right, a negative yaw. Mouse away
	// from the player (up, negative counts): the nose goes up, a positive pitch.
	pendingYaw_ = std::clamp(pendingYaw_ - dx * scale, -kMaxPending, kMaxPending);
	pendingPitch_ = std::clamp(pendingPitch_ - dy * scale, -kMaxPending, kMaxPending);
	if(std::fabs(pendingYaw_) < kNothing)
		pendingYaw_ = 0;
	if(std::fabs(pendingPitch_) < kNothing)
		pendingPitch_ = 0;

	// ---- handed out as a new movement, no faster than a controller can turn
	double nominalYaw = 0, nominalPitch = 0; // the speed of what is being told
	for(const Step &step : steps_)
	{
		nominalYaw += step.yaw / window;
		nominalPitch += step.pitch / window;
	}
	Step fresh;
	fresh.yaw = (std::clamp(nominalYaw + pendingYaw_ / window, -kMaxRate, kMaxRate) - nominalYaw) * window;
	fresh.pitch = (std::clamp(nominalPitch + pendingPitch_ / window, -kMaxRate, kMaxRate) - nominalPitch) * window;
	if(fresh.yaw != 0.0 || fresh.pitch != 0.0)
	{
		pendingYaw_ -= fresh.yaw;
		pendingPitch_ -= fresh.pitch;
		steps_.push_back(fresh);
	}

	// ---- the speeds for the time until the next call
	// Each movement at its even speed; the one that ends before the next call is
	// expected gives what is left of it, so that it ends on its angle.
	double rateYaw = 0, ratePitch = 0;
	for(Step &step : steps_)
	{
		if(window - step.age < lastStep_)
		{
			const double most = std::fabs(step.yaw / window), mostPitch = std::fabs(step.pitch / window);
			step.rateYaw = std::clamp((step.yaw - step.toldYaw) / lastStep_, -most, most);
			step.ratePitch = std::clamp((step.pitch - step.toldPitch) / lastStep_, -mostPitch, mostPitch);
		}
		else
		{
			step.rateYaw = step.yaw / window;
			step.ratePitch = step.pitch / window;
		}
		rateYaw += step.rateYaw;
		ratePitch += step.ratePitch;
	}

	motion = {};
	motion.gyro[0] = static_cast<float>(ratePitch);
	motion.gyro[1] = static_cast<float>(rateYaw);
	motion.gyro[2] = 0.0f;
	motion.accel[0] = 0.0f;
	motion.accel[1] = 1.0f;
	motion.accel[2] = 0.0f;
	motion.orient[0] = 0.0f;
	motion.orient[1] = static_cast<float>(std::sin(heading_ / 2.0));
	motion.orient[2] = 0.0f;
	motion.orient[3] = static_cast<float>(std::cos(heading_ / 2.0));
	return !steps_.empty() || pendingYaw_ != 0.0 || pendingPitch_ != 0.0;
}

} // namespace psr
