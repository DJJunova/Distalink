// What a still picture is, read from its pixels: whether it shows anything, and how light it is
// where the interface writes. Nothing here needs a graphics card.
#include "render/Backdrop.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace psr {

PictureContent LookAt(const StillPicture &picture)
{
	PictureContent content;
	if(!picture.Usable())
		return content;
	// (one pixel in sixteen each way: some eight thousand for a picture of 1080 lines)
	double sum = 0, squares = 0;
	int64_t count = 0;
	for(int y = 8; y < picture.height; y += 16)
	{
		const uint8_t *row = picture.pixels.data() + static_cast<size_t>(y) * picture.width * 4;
		for(int x = 8; x < picture.width; x += 16)
		{
			const uint8_t *p = row + static_cast<size_t>(x) * 4;
			const double luma = 0.0722 * p[0] + 0.7152 * p[1] + 0.2126 * p[2];
			sum += luma;
			squares += luma * luma;
			count++;
		}
	}
	if(count == 0)
		return content;
	content.light = sum / static_cast<double>(count);
	content.spread = std::sqrt(std::max(0.0, squares / static_cast<double>(count) - content.light * content.light));
	return content;
}

PictureLight LightOf(const StillPicture &picture)
{
	PictureLight out;
	if(!picture.Usable())
		return out;
	const auto lightest = [&](double fromX, double toX, double fromY, double toY) {
		std::array<int, 256> counts{};
		int all = 0;
		for(int y = static_cast<int>(picture.height * fromY) + 2; y < static_cast<int>(picture.height * toY); y += 6)
		{
			const uint8_t *row = picture.pixels.data() + static_cast<size_t>(y) * picture.width * 4;
			for(int x = static_cast<int>(picture.width * fromX) + 2; x < static_cast<int>(picture.width * toX); x += 10)
			{
				const uint8_t *p = row + static_cast<size_t>(x) * 4;
				counts[std::min(255, (p[0] * 19 + p[1] * 183 + p[2] * 54) >> 8)]++;
				all++;
			}
		}
		// (all but its lightest eighth)
		int left = all / 8, level = 255;
		while(level > 0 && left >= counts[level])
			left -= counts[level--];
		return static_cast<float>(all > 0 ? level : 0);
	};
	out.left = lightest(0.0, 0.44, 0.14, 0.64);
	out.top = lightest(0.0, 1.0, 0.0, 0.1);
	out.bottom = lightest(0.0, 0.8, 0.66, 1.0);
	return out;
}

float ShadeFor(float light, float after)
{
	constexpr float kReadable = 100.0f, kInk = 20.0f;
	if(light <= kReadable)
		return 0.0f;
	const float all = (light - kReadable) / (light - kInk);
	return std::clamp(1.0f - (1.0f - all) / std::max(0.05f, 1.0f - after), 0.0f, 0.85f);
}

bool MenuPresses::Pressed(int64_t nowUs)
{
	constexpr int64_t kStandsUs = 180 * 1000000ll; // (longer ago, the game has moved on)
	pressedUs_ = nowUs;
	if(keptUs_ != 0 && nowUs - keptUs_ < kStandsUs)
		return false;
	keptUs_ = nowUs;
	return true;
}

bool MenuPresses::Shown(int64_t nowUs) const
{
	constexpr int64_t kStaysUs = 60 * 1000000ll;
	return keptUs_ != 0 && nowUs - pressedUs_ < kStaysUs;
}

} // namespace psr
