#pragma once

#include <windows.h>

#include <functional>

namespace psr {

/// An invisible child window laid over the interface while the mouse is
/// captured for the game: clicks stop reaching the page, the pointer can be
/// hidden, and its position is reported for the touchpad mode.
class InputShield
{
public:
	/// x, y: 0..1 inside the window's client area.
	using PointerHandler = std::function<void(float x, float y)>;

	InputShield() = default;
	~InputShield();
	InputShield(const InputShield &) = delete;
	InputShield &operator=(const InputShield &) = delete;

	bool Create(HINSTANCE instance, HWND parent, PointerHandler onPointer);
	void Destroy();
	void Show(bool hidePointer);
	void Hide();
	bool Visible() const { return visible_; }
	/// The parent was resized.
	void Layout();

private:
	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

	HWND hwnd_ = nullptr;
	HWND parent_ = nullptr;
	PointerHandler onPointer_;
	bool visible_ = false;
	bool hidePointer_ = false;
};

} // namespace psr
