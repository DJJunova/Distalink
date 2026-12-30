#include "ui/MainWindow.h"

#include "app/MainThread.h"
#include "util/Log.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <climits>

namespace psr {

namespace {

constexpr wchar_t kClassName[] = L"DistalinkMainWindow";
constexpr wchar_t kHandleClassName[] = L"DistalinkResizeHandle";
constexpr wchar_t kCoverClassName[] = L"DistalinkCover";
constexpr UINT_PTR kUncoverTimer = 0x436F; // (the application's own timers are App.cpp's)
constexpr UINT kUncoverMs = 100;
constexpr int kMinWidth = 360;
constexpr int kMinHeight = 240;
constexpr int kResizeHandleHeight = 6;
constexpr int kResizeCornerWidth = 16;

int Scale(HWND hwnd, int value)
{
	return MulDiv(value, static_cast<int>(GetDpiForWindow(hwnd)), 96);
}

} // namespace

MainWindow::~MainWindow()
{
	if(hwnd_)
		DestroyWindow(hwnd_);
}

bool MainWindow::Create(HINSTANCE instance, Events events)
{
	events_ = std::move(events);

	WNDCLASSEXW windowClass{ sizeof(WNDCLASSEXW) };
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = instance;
	windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	// Icon 1 of the executable (res/Distalink.rc), at the sizes the title bar and the taskbar use.
	windowClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
			GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
	windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
			GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
	if(!windowClass.hIcon)
		windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
	windowClass.lpszClassName = kClassName;
	RegisterClassExW(&windowClass);

	WNDCLASSEXW handleClass{ sizeof(WNDCLASSEXW) };
	handleClass.lpfnWndProc = ResizeHandleProc;
	handleClass.hInstance = instance;
	handleClass.hCursor = LoadCursorW(nullptr, IDC_SIZENS);
	handleClass.lpszClassName = kHandleClassName;
	RegisterClassExW(&handleClass);

	// Centre a comfortable default size on the monitor under the pointer.
	POINT cursor{};
	GetCursorPos(&cursor);
	MONITORINFO monitor{ sizeof(MONITORINFO) };
	GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
	const int workWidth = monitor.rcWork.right - monitor.rcWork.left;
	const int workHeight = monitor.rcWork.bottom - monitor.rcWork.top;
	int width = workWidth * 3 / 4;
	int height = workHeight * 3 / 4;
	if(width > 1680 * workWidth / 1920 && workWidth > 2560)
		width = workWidth * 2 / 3;
	if(width < kMinWidth)
		width = kMinWidth;
	if(height < kMinHeight)
		height = kMinHeight;
	const int x = monitor.rcWork.left + (workWidth - width) / 2;
	const int y = monitor.rcWork.top + (workHeight - height) / 2;

	// No redirection bitmap: the window content is a Direct3D swap chain and the
	// interface (a child window) is composited above it by Windows.
	// WS_CLIPCHILDREN must stay off: it would cut the swap chain away under the
	// web view and leave the window see-through there (checked by --layer-test).
	hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_APPWINDOW, kClassName, L"Distalink", WS_OVERLAPPEDWINDOW, x, y, width,
			height, nullptr, nullptr, instance, this);
	if(!hwnd_)
	{
		LogError("window", "CreateWindowEx failed: {}", GetLastError());
		return false;
	}

	resizeHandle_ = CreateWindowExW(WS_EX_LAYERED, kHandleClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, width, 6, hwnd_, nullptr,
			instance, nullptr);
	if(resizeHandle_)
		SetLayeredWindowAttributes(resizeHandle_, 0, 1, LWA_ALPHA);

	MainThread::Init(hwnd_, kTaskMessage);

	// (the raw keyboard and mouse are asked for when the window becomes the
	// active one: see ListenToRawInput)

	// Recompute the frame now that the window procedure removes the caption.
	// (without activating it: a window not shown yet would take the keyboard, and Windows
	// loads its text input for that, over ten milliseconds before anything else can start)
	SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	LayoutResizeHandle();
	return true;
}

void MainWindow::Show(int showCommand)
{
	ShowWindow(hwnd_, showCommand);
	UpdateWindow(hwnd_);
}

void MainWindow::Cover()
{
	if(cover_ || !hwnd_)
		return;
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	WNDCLASSEXW coverClass{ sizeof(WNDCLASSEXW) };
	coverClass.lpfnWndProc = DefWindowProcW;
	coverClass.hInstance = instance;
	coverClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	coverClass.hbrBackground = CreateSolidBrush(frameColor_); // (goes with the class)
	coverClass.lpszClassName = kCoverClassName;
	if(!RegisterClassExW(&coverClass))
	{
		DeleteObject(coverClass.hbrBackground);
		return;
	}
	RECT client{};
	GetClientRect(hwnd_, &client);
	// (layered: a child of a window without a surface has one of its own only that way;
	// disabled: the mouse goes through to the window)
	cover_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kCoverClassName, L"", WS_CHILD | WS_DISABLED, 0, 0, client.right,
			client.bottom, hwnd_, nullptr, instance, nullptr);
	if(!cover_)
	{
		UnregisterClassW(kCoverClassName, instance);
		return;
	}
	SetLayeredWindowAttributes(cover_, 0, 255, LWA_ALPHA);
	SetWindowPos(cover_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	UpdateWindow(cover_);
}

void MainWindow::Uncover()
{
	if(cover_ && !SetTimer(hwnd_, kUncoverTimer, kUncoverMs, nullptr))
		RemoveCover();
}

void MainWindow::RemoveCover()
{
	if(!cover_)
		return;
	DestroyWindow(cover_);
	cover_ = nullptr;
	UnregisterClassW(kCoverClassName, GetModuleHandleW(nullptr));
}

/// Raw keyboard and mouse: game input and shortcuts work whichever child window
/// holds the focus. The web view lives in another process, so the events have to
/// be requested whatever has the focus (INPUTSINK), which makes Windows send them
/// even while another program is in front. Nothing is done with those (the
/// receiver only looks at what comes while this window is the foreground one),
/// but every movement of the mouse, a thousand times a second and more with a
/// gaming mouse, still woke this thread up for as long as Distalink was open.
/// So they are only asked for while this window is the active one.
void MainWindow::ListenToRawInput(bool listen)
{
	if(!hwnd_ || listen == listeningToRawInput_)
		return;
	RAWINPUTDEVICE devices[2]{};
	devices[0].usUsagePage = 0x01;
	devices[0].usUsage = 0x06; // keyboard
	devices[1].usUsagePage = 0x01;
	devices[1].usUsage = 0x02; // mouse
	for(RAWINPUTDEVICE &device : devices)
	{
		// (to stop, the target must be left empty)
		device.dwFlags = listen ? RIDEV_INPUTSINK : RIDEV_REMOVE;
		device.hwndTarget = listen ? hwnd_ : nullptr;
	}
	if(RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE)))
	{
		listeningToRawInput_ = listen;
		LogDebug("window", "Raw keyboard and mouse: {}", listen ? "listening" : "no longer listening");
	}
	else
		LogWarn("window", "RegisterRawInputDevices ({}) failed: {}", listen ? "listen" : "stop", GetLastError());
}

bool MainWindow::Maximized() const
{
	return hwnd_ && IsZoomed(hwnd_);
}

bool MainWindow::Minimized() const
{
	return hwnd_ && IsIconic(hwnd_);
}

bool MainWindow::GetWindowedPlacement(WINDOWPLACEMENT &placement) const
{
	if(fullscreen_)
	{
		placement = savedPlacement_;
		return true;
	}
	placement.length = sizeof(WINDOWPLACEMENT);
	return hwnd_ && GetWindowPlacement(hwnd_, &placement);
}

void MainWindow::Minimize()
{
	ShowWindow(hwnd_, SW_MINIMIZE);
}

void MainWindow::ToggleMaximize()
{
	if(fullscreen_)
		return;
	ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
}

void MainWindow::RequestClose()
{
	PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

SIZE MainWindow::ClientSize() const
{
	RECT rect{};
	GetClientRect(hwnd_, &rect);
	return SIZE{ rect.right - rect.left, rect.bottom - rect.top };
}

void MainWindow::RaiseResizeHandle()
{
	if(resizeHandle_)
		SetWindowPos(resizeHandle_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void MainWindow::HidePointer(bool hide)
{
	if(pointerHidden_ == hide)
		return;
	pointerHidden_ = hide;
	// (Windows only asks again when it moves)
	POINT at{};
	if(hwnd_ && GetCursorPos(&at) && WindowFromPoint(at) == hwnd_)
	{
		pointer_ = at;
		SetCursor(hide ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
	}
}

void MainWindow::SetSquareCorners(bool square)
{
	if(!hwnd_)
		return;
	// (an older Windows does not know the attribute, and rounds nothing)
	const DWM_WINDOW_CORNER_PREFERENCE corners = square ? DWMWCP_DONOTROUND : DWMWCP_DEFAULT;
	DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
}

void MainWindow::SetFrameAppearance(COLORREF border, bool dark)
{
	frameColor_ = border;
	BOOL useDark = dark ? TRUE : FALSE;
	DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
	DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

// ------------------------------------------------- telling the user something

bool MainWindow::Notify(const std::wstring &title, const std::wstring &text, bool silent)
{
	if(!hwnd_)
		return false;
	NOTIFYICONDATAW data{ sizeof(NOTIFYICONDATAW) };
	data.hWnd = hwnd_;
	data.uID = 1;
	data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO | NIF_SHOWTIP;
	data.uCallbackMessage = kNotifyMessage;
	data.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd_, GCLP_HICONSM));
	if(!data.hIcon)
		data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
	wcsncpy_s(data.szTip, L"Distalink", _TRUNCATE);
	wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
	wcsncpy_s(data.szInfo, text.c_str(), _TRUNCATE);
	// The application's own large icon beside the text.
	data.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | (silent ? NIIF_NOSOUND : 0);
	data.hBalloonIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd_, GCLP_HICON));
	// An icon left by a notification before this one is reused.
	bool ok = Shell_NotifyIconW(notifying_ ? NIM_MODIFY : NIM_ADD, &data) != FALSE;
	if(!ok && !notifying_)
	{
		// (an icon of ours that outlived a crash of the taskbar: replace it)
		Shell_NotifyIconW(NIM_DELETE, &data);
		ok = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
	}
	if(!ok)
	{
		LogWarn("window", "The Windows notification could not be shown: {}", GetLastError());
		return false;
	}
	notifying_ = true;
	data.uVersion = NOTIFYICON_VERSION_4;
	Shell_NotifyIconW(NIM_SETVERSION, &data);
	return true;
}

void MainWindow::ClearNotification()
{
	if(!notifying_ || !hwnd_)
		return;
	notifying_ = false;
	NOTIFYICONDATAW data{ sizeof(NOTIFYICONDATAW) };
	data.hWnd = hwnd_;
	data.uID = 1;
	Shell_NotifyIconW(NIM_DELETE, &data);
}

void MainWindow::FlashTaskbar(bool flash)
{
	if(!hwnd_)
		return;
	FLASHWINFO info{ sizeof(FLASHWINFO) };
	info.hwnd = hwnd_;
	info.dwFlags = flash ? (FLASHW_TRAY | FLASHW_TIMERNOFG) : FLASHW_STOP;
	info.uCount = flash ? UINT_MAX : 0;
	FlashWindowEx(&info);
}

void MainWindow::RaiseWithoutFocus()
{
	if(!hwnd_)
		return;
	if(IsIconic(hwnd_))
		ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
	// "Always on top" for an instant puts the window above the others; taking the
	// flag away again leaves it there until the user brings something else forward.
	SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void MainWindow::BringToFront()
{
	if(!hwnd_)
		return;
	if(IsIconic(hwnd_))
		ShowWindow(hwnd_, SW_RESTORE);
	SetForegroundWindow(hwnd_);
}

void MainWindow::LayoutResizeHandle()
{
	if(!resizeHandle_)
		return;
	const bool show = !fullscreen_ && !IsZoomed(hwnd_) && !IsIconic(hwnd_);
	if(!show)
	{
		ShowWindow(resizeHandle_, SW_HIDE);
		return;
	}
	RECT client{};
	GetClientRect(hwnd_, &client);
	const int border = Scale(hwnd_, kResizeHandleHeight);
	HRGN rim = CreateRectRgn(0, 0, client.right, client.bottom);
	HRGN interior = CreateRectRgn(border, border, client.right - border, client.bottom - border);
	const bool valid = rim && interior && CombineRgn(rim, rim, interior, RGN_DIFF) != ERROR;
	if(interior)
		DeleteObject(interior);
	// The centre belongs to the game or WebView. Windows owns the region on success.
	if(!valid || !SetWindowRgn(resizeHandle_, rim, FALSE))
	{
		if(rim)
			DeleteObject(rim);
		ShowWindow(resizeHandle_, SW_HIDE);
		return;
	}
	SetWindowPos(resizeHandle_, HWND_TOP, 0, 0, client.right, client.bottom, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void MainWindow::SetFullscreen(bool fullscreen)
{
	if(fullscreen == fullscreen_ || !hwnd_)
		return;

	if(fullscreen)
	{
		// (a minimised window has no place on screen to remember or to fill)
		if(IsIconic(hwnd_))
			ShowWindow(hwnd_, SW_RESTORE);
		savedStyle_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
		savedPlacement_.length = sizeof(WINDOWPLACEMENT);
		GetWindowPlacement(hwnd_, &savedPlacement_);

		MONITORINFO monitor{ sizeof(MONITORINFO) };
		GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor);
		fullscreen_ = true;
		SetWindowLongPtrW(hwnd_, GWL_STYLE, (savedStyle_ & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | WS_POPUP | WS_VISIBLE);
		SetWindowPos(hwnd_, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
				monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
	}
	else
	{
		fullscreen_ = false;
		SetWindowLongPtrW(hwnd_, GWL_STYLE, savedStyle_ | WS_VISIBLE);
		SetWindowPlacement(hwnd_, &savedPlacement_);
		SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
	}
	LayoutResizeHandle();
	if(events_.onFullscreenChange)
		events_.onFullscreenChange(fullscreen_);
}

void MainWindow::FitFullscreen()
{
	if(!fullscreen_ || !hwnd_ || IsIconic(hwnd_))
		return;
	MONITORINFO monitor{ sizeof(MONITORINFO) };
	if(!GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor))
		return;
	SetWindowPos(hwnd_, nullptr, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
			monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

LRESULT CALLBACK MainWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	MainWindow *self = nullptr;
	if(message == WM_NCCREATE)
	{
		auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
		self = static_cast<MainWindow *>(create->lpCreateParams);
		self->hwnd_ = hwnd;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
	}
	else
		self = reinterpret_cast<MainWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

	if(self)
		return self->HandleMessage(message, wParam, lParam);
	return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
	switch(message)
	{
		case kTaskMessage:
			MainThread::Drain();
			return 0;

		case WM_MOUSEMOVE:
		{
			// (Windows also says so when a window comes or goes under a pointer that stays still)
			POINT at{};
			GetCursorPos(&at);
			if(at.x == pointer_.x && at.y == pointer_.y)
				break;
			pointer_ = at;
			if(events_.onPointer)
				events_.onPointer(false);
			break;
		}
		case WM_LBUTTONDOWN:
		case WM_RBUTTONDOWN:
			if(events_.onPointer)
				events_.onPointer(message == WM_LBUTTONDOWN);
			break;
		case WM_SETCURSOR:
			if(pointerHidden_ && LOWORD(lParam) == HTCLIENT)
			{
				SetCursor(nullptr);
				return TRUE;
			}
			break;

		case kNotifyMessage:
			// (version 4 of the notification icon: the event is the low word)
			switch(LOWORD(lParam))
			{
				case NIN_BALLOONUSERCLICK:
				case NIN_SELECT:
				case NIN_KEYSELECT:
					if(events_.onNotificationClick)
						events_.onNotificationClick();
					break;
				default:
					break;
			}
			return 0;

		case WM_NCCALCSIZE:
			if(wParam && !fullscreen_)
			{
				// Keep the standard left, right and bottom resize borders (they are
				// outside the visible frame) and give the caption area to the client.
				auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(lParam);
				const LONG top = params->rgrc[0].top;
				DefWindowProcW(hwnd_, message, wParam, lParam);
				params->rgrc[0].top = top;
				if(IsZoomed(hwnd_))
				{
					// A maximised window overhangs the monitor by the frame thickness.
					const UINT dpi = GetDpiForWindow(hwnd_);
					params->rgrc[0].top += GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);

					// A taskbar that hides itself only comes back for a window that does
					// not cover the whole screen: leave it a sliver on its edge, or Windows
					// takes this window for a fullscreen one and keeps the taskbar away.
					APPBARDATA state{ sizeof(APPBARDATA) };
					MONITORINFO monitor{ sizeof(MONITORINFO) };
					if((SHAppBarMessage(ABM_GETSTATE, &state) & ABS_AUTOHIDE) != 0
							&& GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor))
					{
						const auto hiddenBar = [&monitor](UINT edge) {
							APPBARDATA query{ sizeof(APPBARDATA) };
							query.uEdge = edge;
							query.rc = monitor.rcMonitor;
							return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &query) != 0;
						};
						constexpr LONG kSliver = 2;
						if(hiddenBar(ABE_BOTTOM))
							params->rgrc[0].bottom -= kSliver;
						else if(hiddenBar(ABE_TOP))
							params->rgrc[0].top += kSliver;
						else if(hiddenBar(ABE_LEFT))
							params->rgrc[0].left += kSliver;
						else if(hiddenBar(ABE_RIGHT))
							params->rgrc[0].right -= kSliver;
					}
				}
				return 0;
			}
			break;

		case WM_GETMINMAXINFO:
		{
			auto *info = reinterpret_cast<MINMAXINFO *>(lParam);
			info->ptMinTrackSize.x = Scale(hwnd_, kMinWidth);
			info->ptMinTrackSize.y = Scale(hwnd_, kMinHeight);
			return 0;
		}

		case WM_ERASEBKGND:
			return 1;

		case WM_PAINT:
		{
			PAINTSTRUCT paint;
			BeginPaint(hwnd_, &paint);
			EndPaint(hwnd_, &paint);
			return 0;
		}

		case WM_SIZE:
		{
			LayoutResizeHandle();
			if(cover_)
				SetWindowPos(cover_, HWND_BOTTOM, 0, 0, LOWORD(lParam), HIWORD(lParam), SWP_NOACTIVATE);
			if(events_.onResize)
				events_.onResize(LOWORD(lParam), HIWORD(lParam), wParam == SIZE_MINIMIZED);
			return 0;
		}

		case WM_TIMER:
			if(wParam == kUncoverTimer)
			{
				KillTimer(hwnd_, kUncoverTimer);
				RemoveCover();
				return 0;
			}
			break;

		case WM_DPICHANGED:
		{
			// (a fullscreen picture fills its monitor whatever the scale says)
			if(fullscreen_)
			{
				FitFullscreen();
				return 0;
			}
			const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
			SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
					suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		}

		case WM_ACTIVATE:
			// (before the owner hears of it: what it does on activation may count on
			// the keys that follow)
			ListenToRawInput(LOWORD(wParam) != WA_INACTIVE);
			if(events_.onActivate)
				events_.onActivate(LOWORD(wParam) != WA_INACTIVE);
			break;

		case WM_ACTIVATEAPP:
		case WM_SETFOCUS:
			// Whatever way the keyboard comes to this window, it is listened to: a
			// keyboard that stays deaf is the one thing that must not happen. (Asking
			// twice changes nothing; only losing the activation stops the listening.)
			if(message == WM_SETFOCUS || wParam)
				ListenToRawInput(true);
			break;

		case WM_INPUT:
			if(events_.onRawInput)
				events_.onRawInput(reinterpret_cast<HRAWINPUT>(lParam));
			break; // DefWindowProc must still run to release the input buffer

		case WM_SYSCOMMAND:
			// Pressing Alt alone would open the hidden system menu and steal the keyboard.
			if((wParam & 0xFFF0) == SC_KEYMENU && lParam == 0)
				return 0;
			// A fullscreen picture is not a window to drag, size or maximise: a strip of
			// the page that acts as a title bar (it moves the window otherwise) must not
			// be able to pull the picture away from the screen it fills.
			if(fullscreen_ && !IsIconic(hwnd_))
			{
				const WPARAM command = wParam & 0xFFF0;
				if(command == SC_MOVE || command == SC_SIZE || command == SC_MAXIMIZE)
					return 0;
			}
			break;

		case WM_POWERBROADCAST:
			if(events_.onPower)
			{
				if(wParam == PBT_APMSUSPEND)
					events_.onPower(true);
				else if(wParam == PBT_APMRESUMEAUTOMATIC)
					events_.onPower(false);
			}
			return TRUE;

		case WM_DISPLAYCHANGE:
			// The screen changed size under a fullscreen picture: fill the new one.
			FitFullscreen();
			if(events_.onDisplayChange)
				events_.onDisplayChange();
			break;

		case WM_QUERYENDSESSION:
			return TRUE;

		case WM_ENDSESSION:
			// Windows is closing the session (shutdown, sign-out) and ends the program
			// right after this message, without WM_CLOSE: leave properly while there is
			// time (the stream is closed, the console told, the settings written).
			if(wParam)
			{
				sessionEnding_ = true;
				if(events_.onCloseRequest)
					events_.onCloseRequest();
				// The program may be ended as soon as this returns: the last lines too.
				Log::Flush();
			}
			return 0;

		case WM_CLOSE:
			if(events_.onCloseRequest)
				events_.onCloseRequest();
			else
				DestroyWindow(hwnd_);
			return 0;

		case WM_DESTROY:
			ClearNotification();
			MainThread::Shutdown();
			hwnd_ = nullptr;
			resizeHandle_ = nullptr;
			cover_ = nullptr; // (its child: Windows destroys it with it)
			PostQuitMessage(0);
			return 0;

		default:
			break;
	}
	return DefWindowProcW(hwnd_, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::ResizeHandleProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch(message)
	{
		case WM_NCHITTEST:
		{
			RECT rect{};
			GetWindowRect(hwnd, &rect);
			const int x = GET_X_LPARAM(lParam);
			const int y = GET_Y_LPARAM(lParam);
			const int corner = Scale(hwnd, kResizeCornerWidth);
			if(y < rect.top + corner)
				return x < rect.left + corner ? HTTOPLEFT : x >= rect.right - corner ? HTTOPRIGHT : HTTOP;
			if(y >= rect.bottom - corner)
				return x < rect.left + corner ? HTBOTTOMLEFT : x >= rect.right - corner ? HTBOTTOMRIGHT : HTBOTTOM;
			if(x < rect.left + corner)
				return HTLEFT;
			return HTRIGHT;
		}
		case WM_NCLBUTTONDOWN:
		case WM_NCLBUTTONDBLCLK:
			// Let the main window run the standard sizing loop.
			return SendMessageW(GetParent(hwnd), message, wParam, lParam);
		case WM_ERASEBKGND:
			return 1;
		default:
			break;
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace psr
