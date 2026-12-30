#pragma once

#include <windows.h>

#include <climits>
#include <functional>
#include <string>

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
		/// The pointer moved, or a button was pressed, over the window itself: over the picture,
		/// while the interface is out of the way.
		std::function<void(bool pressed)> onPointer;
		/// true: the PC is about to sleep. false: it just woke up.
		std::function<void(bool suspending)> onPower;
		std::function<void()> onDisplayChange;
		std::function<void(bool fullscreen)> onFullscreenChange;
		/// The user clicked the notification shown by Notify (or its icon).
		std::function<void()> onNotificationClick;
	};

	static constexpr UINT kTaskMessage = WM_APP + 1;
	static constexpr UINT kNotifyMessage = WM_APP + 2;

	MainWindow() = default;
	~MainWindow();

	bool Create(HINSTANCE instance, Events events);
	void Show(int showCommand);
	HWND Handle() const { return hwnd_; }

	/// The window has no surface of its own (see Create): until the renderer has drawn in
	/// it, which waits for the graphics driver, there is only a hole in a frame. Cover fills
	/// it at once with the colour of the frame, under the interface; Uncover takes that away
	/// a moment later, once the renderer's own picture is surely on screen.
	void Cover();
	void Uncover();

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

	/// No pointer over the window itself (see onPointer).
	void HidePointer(bool hide);
	/// Where the pointer is now is where it was already (see onPointer).
	void NotePointer() { GetCursorPos(&pointer_); }

	/// Square corners (while a stream is shown in a window), or those Windows 11 gives
	/// every window. It composes the desktop anew for a window whose corners are
	/// rounded, and its picture is then on screen a refresh later than it could be;
	/// with square ones the display takes the picture straight from the window, the
	/// interface over it included. Measured on Windows 11 at 240 Hz: 7.4 ms from the
	/// arrival of a picture to the screen instead of 11.1.
	void SetSquareCorners(bool square);

	/// Colour of the window frame drawn by Windows (COLORREF) and dark frame flag.
	void SetFrameAppearance(COLORREF border, bool dark);

	// ---- telling the user something while they are in another program
	/// A Windows notification with the application's icon (it also puts that icon
	/// in the notification area until ClearNotification). silent: Windows plays no
	/// sound with it.
	bool Notify(const std::wstring &title, const std::wstring &text, bool silent);
	void ClearNotification();
	bool NotificationShown() const { return notifying_; }
	/// The taskbar button flashes until the window comes to the foreground.
	void FlashTaskbar(bool flash);
	/// Puts the window above the others without giving it the keyboard: whatever
	/// the user is typing elsewhere keeps going there.
	void RaiseWithoutFocus();
	/// Restores the window and makes it the active one (after a click of the user's).
	void BringToFront();

private:
	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	static LRESULT CALLBACK ResizeHandleProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	void RemoveCover();
	LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
	void LayoutResizeHandle();
	/// Fullscreen: covers the monitor the window is on, as it is now.
	void FitFullscreen();
	/// Asks Windows for the raw keyboard and mouse (true) or stops asking (false).
	void ListenToRawInput(bool listen);

	HWND hwnd_ = nullptr;
	HWND resizeHandle_ = nullptr;
	HWND cover_ = nullptr;
	COLORREF frameColor_ = RGB(0x0B, 0x16, 0x22);
	Events events_;
	bool pointerHidden_ = false;
	POINT pointer_{ LONG_MIN, LONG_MIN };
	bool listeningToRawInput_ = false;
	bool fullscreen_ = false;
	bool sessionEnding_ = false;
	bool notifying_ = false;
	LONG_PTR savedStyle_ = 0;
	WINDOWPLACEMENT savedPlacement_{ sizeof(WINDOWPLACEMENT) };
};

} // namespace psr
