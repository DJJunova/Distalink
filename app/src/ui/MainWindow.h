#pragma once

#include <windows.h>

#include <functional>

namespace psr {

/// The application window: no system title bar (the web interface draws its
/// own), standard resize borders, snap and shadow, borderless fullscreen.
class MainWindow
{
public:
	struct Events
	{
		std::function<void(int width, int height, bool minimized)> onResize;
		std::function<void()> onCloseRequest;
		std::function<void(bool active)> onActivate;
		std::function<void(HRAWINPUT input)> onRawInput;
		/// true: the PC is about to sleep. false: it just woke up.
		std::function<void(bool suspending)> onPower;
		std::function<void()> onDisplayChange;
		std::function<void(bool fullscreen)> onFullscreenChange;
	};

	static constexpr UINT kTaskMessage = WM_APP + 1;

	MainWindow() = default;
	~MainWindow();

	bool Create(HINSTANCE instance, Events events);
	void Show(int showCommand);
	HWND Handle() const { return hwnd_; }

	void SetFullscreen(bool fullscreen);
	bool Fullscreen() const { return fullscreen_; }
	bool Maximized() const;
	bool Minimized() const;
	void Minimize();
	void ToggleMaximize();
	void RequestClose();
	/// Windows is closing the session (shutdown, restart, sign-out): the close that
	/// follows is not the user's.
	bool SessionEnding() const { return sessionEnding_; }
	SIZE ClientSize() const;
	bool GetWindowedPlacement(WINDOWPLACEMENT &placement) const;

	/// The child window that carries the web interface was (re)created: put the
	/// resize border back above it.
	void RaiseResizeHandle();

	/// Colour of the window frame drawn by Windows (COLORREF) and dark frame flag.
	void SetFrameAppearance(COLORREF border, bool dark);

private:
	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	static LRESULT CALLBACK ResizeHandleProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
	void LayoutResizeHandle();
	/// Fullscreen: covers the monitor the window is on, as it is now.
	void FitFullscreen();
	/// Asks Windows for the raw keyboard and mouse (true) or stops asking (false).
	void ListenToRawInput(bool listen);

	HWND hwnd_ = nullptr;
	HWND resizeHandle_ = nullptr;
	Events events_;
	bool listeningToRawInput_ = false;
	bool fullscreen_ = false;
	bool sessionEnding_ = false;
	LONG_PTR savedStyle_ = 0;
	WINDOWPLACEMENT savedPlacement_{ sizeof(WINDOWPLACEMENT) };
};

} // namespace psr
