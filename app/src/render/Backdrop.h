#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace psr {

/// A still picture in memory: BGRA, 8 bits per colour, no space between its rows.
struct StillPicture
{
	int width = 0;
	int height = 0;
	std::vector<uint8_t> pixels;
	bool Usable() const { return width > 0 && height > 0 && pixels.size() == static_cast<size_t>(width) * height * 4; }
};

/// How the still picture behind the interface is shown. The page decides (see
/// ui/js/lib/scene.js): it knows where its texts stand.
struct BackdropLook
{
	/// How much one edge of the window is darkened: `edge` at the edge itself, `middle` at the
	/// distance `near_` from it, nothing at `far_`. Distances are shares of the window.
	struct Edge
	{
		float edge = 0, middle = 0, near_ = 0, far_ = 0;
		bool operator==(const Edge &) const = default;
	};
	Edge left, right, top, bottom;
	float veil = 0;   // the same everywhere, 0..1
	float blur = 0;   // 0..1
	float colour = 1; // 0: grey
	bool operator==(const BackdropLook &) const = default;
};

/// What a picture has to show: how light it is on average and how much it varies (0..255 each).
/// The black of a loading screen, or a plain colour, is not a picture to keep.
struct PictureContent
{
	double light = 0;
	double spread = 0;
	bool Worth() const { return light > 9.0 && spread > 7.0; }
};
PictureContent LookAt(const StillPicture &picture);

/// How light it is where the interface writes (0 to 255, its lightest parts: a word can be on
/// any of them): the left half beside the console's name, the top and the bottom.
struct PictureLight
{
	float left = 0.0f;
	float top = 0.0f;
	float bottom = 0.0f;
};
PictureLight LightOf(const StillPicture &picture);
/// How dark a shade must be over something that light for white words to be read easily on it
/// (a contrast of 4.5 at least). after: what already darkens it.
float ShadeFor(float light, float after);

/// The console's own menu is called and left with the same button, and nothing tells which of
/// the two a press was. The picture of the first press is the game's: it is the one a stream
/// leaves when it ends soon after a press, that menu being what the window shows by then.
class MenuPresses
{
public:
	/// The button was pressed. true: the picture of now is the game's, to be kept.
	bool Pressed(int64_t nowUs);
	/// The stream ends: that menu is most likely on screen.
	bool Shown(int64_t nowUs) const;
	void Clear() { keptUs_ = pressedUs_ = 0; }

private:
	int64_t keptUs_ = 0;
	int64_t pressedUs_ = 0;
};

} // namespace psr
