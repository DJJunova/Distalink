#include "ui/PsnLoginWindow.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <wrl.h>

#include <algorithm>

using Microsoft::WRL::Callback;

namespace psr {

namespace {

constexpr wchar_t kClassName[] = L"DistalinkPsnLogin";
constexpr UINT_PTR kQuietTimer = 1;

/// "https://my.account.sony.com/..." -> "my.account.sony.com"
std::wstring HostOf(const std::wstring &url)
{
	const size_t scheme = url.find(L"://");
	if(scheme == std::wstring::npos)
		return {};
	const size_t start = scheme + 3;
	size_t end = url.find_first_of(L"/?#", start);
	if(end == std::wstring::npos)
		end = url.size();
	return url.substr(start, end - start);
}

} // namespace

PsnLoginWindow::~PsnLoginWindow()
{
	done_ = nullptr;
	Finish(false, {});
}

bool PsnLoginWindow::Open(HINSTANCE instance, HWND owner, ICoreWebView2Environment *environment, const Page &page, Done done)
{
	if(hwnd_ || !environment || !page.parse)
		return false;

	WNDCLASSEXW windowClass{ sizeof(WNDCLASSEXW) };
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = instance;
	windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	windowClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
			GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
	windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
			GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
	windowClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
	windowClass.lpszClassName = kClassName;
	RegisterClassExW(&windowClass); // fails harmlessly when already registered

	const UINT dpi = owner ? GetDpiForWindow(owner) : 96;
	const int width = MulDiv(560, static_cast<int>(dpi), 96);
	const int height = MulDiv(800, static_cast<int>(dpi), 96);
	RECT ownerRect{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	if(owner)
		GetWindowRect(owner, &ownerRect);
	MONITORINFO monitor{ sizeof(MONITORINFO) };
	GetMonitorInfoW(MonitorFromRect(&ownerRect, MONITOR_DEFAULTTONEAREST), &monitor);
	int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
	int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
	x = std::max<int>(monitor.rcWork.left, std::min<int>(x, monitor.rcWork.right - width));
	y = std::max<int>(monitor.rcWork.top, std::min<int>(y, monitor.rcWork.bottom - height));

	hwnd_ = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"PlayStation Network", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
			x, y, width, height, owner, nullptr, instance, this);
	if(!hwnd_)
	{
		LogError("psn", "Cannot create the sign-in window: {}", GetLastError());
		return false;
	}
	page_ = page;
	done_ = std::move(done);
	failed_ = false;
	const uint64_t epoch = ++epoch_;
	UpdateTitle(page_.url);
	if(page_.quietMs != 0)
		SetTimer(hwnd_, kQuietTimer, page_.quietMs, nullptr);
	else if(page_.behind)
		SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	else
		ShowWindow(hwnd_, SW_SHOW);

	HRESULT hr = environment->CreateCoreWebView2Controller(hwnd_,
			Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
					[this, epoch](HRESULT result, ICoreWebView2Controller *controller) -> HRESULT {
						OnControllerCreated(result, controller, epoch);
						return S_OK;
					})
					.Get());
	if(FAILED(hr))
	{
		LogError("psn", "Cannot create the sign-in page: {}", HresultText(hr));
		// The caller answers this failure itself (return false): the callback, which
		// would answer "cancelled by the user" for the same request, is not called.
		done_ = nullptr;
		Finish(false, {});
		return false;
	}
	return true;
}

void PsnLoginWindow::OnControllerCreated(HRESULT result, ICoreWebView2Controller *controller, uint64_t epoch)
{
	if(epoch != epoch_ || !hwnd_)
	{
		// The window was closed while the page was being prepared.
		if(controller)
			controller->Close();
		return;
	}
	if(FAILED(result) || !controller)
	{
		LogError("psn", "The sign-in page could not be created: {}", HresultText(result));
		failed_ = true;
		Finish(false, {});
		return;
	}
	controller_ = controller;
	controller_->get_CoreWebView2(&webview_);
	if(!webview_)
	{
		LogError("psn", "The sign-in page could not be created");
		failed_ = true;
		Finish(false, {});
		return;
	}

	wil::com_ptr<ICoreWebView2Settings> settings;
	if(SUCCEEDED(webview_->get_Settings(&settings)) && settings)
	{
		// A plain page: no channel to this program, nothing remembered by the browser.
		settings->put_IsWebMessageEnabled(FALSE);
		settings->put_AreHostObjectsAllowed(FALSE);
		settings->put_AreDevToolsEnabled(FALSE);
		settings->put_IsStatusBarEnabled(FALSE);
		if(auto settings4 = settings.try_query<ICoreWebView2Settings4>())
		{
			settings4->put_IsGeneralAutofillEnabled(FALSE);
			settings4->put_IsPasswordAutosaveEnabled(FALSE);
		}
	}

	webview_->add_NavigationStarting(
			Callback<ICoreWebView2NavigationStartingEventHandler>(
					[this, epoch](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
						wil::unique_cotaskmem_string uri;
						if(FAILED(args->get_Uri(&uri)) || !uri)
							return S_OK;
						std::string code;
						if(page_.parse(uri.get(), code))
						{
							// The redirect page itself is never loaded: its address is all that matters.
							args->put_Cancel(TRUE);
							MainThread::Post([this, epoch, code] {
								if(epoch == epoch_)
									Finish(true, code);
							});
						}
						return S_OK;
					})
					.Get(),
			&navigationToken_);

	webview_->add_SourceChanged(
			Callback<ICoreWebView2SourceChangedEventHandler>([this](ICoreWebView2 *sender, ICoreWebView2SourceChangedEventArgs *) -> HRESULT {
				wil::unique_cotaskmem_string uri;
				if(SUCCEEDED(sender->get_Source(&uri)) && uri)
					UpdateTitle(uri.get());
				return S_OK;
			}).Get(),
			&sourceToken_);

	// Links such as "trouble signing in?" stay in this window.
	webview_->add_NewWindowRequested(
			Callback<ICoreWebView2NewWindowRequestedEventHandler>(
					[this](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
						wil::unique_cotaskmem_string uri;
						if(SUCCEEDED(args->get_Uri(&uri)) && uri && webview_)
							webview_->Navigate(uri.get());
						args->put_Handled(TRUE);
						return S_OK;
					})
					.Get(),
			&newWindowToken_);

	Layout();
	controller_->put_IsVisible(TRUE);
	webview_->Navigate(page_.url.c_str());
	if(page_.quietMs == 0 && !page_.behind)
		controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void PsnLoginWindow::UpdateTitle(const std::wstring &url)
{
	if(!hwnd_)
		return;
	// Showing the site's name lets the user check that the page really is Sony's.
	std::wstring title = Widen(Tr("Connexion PlayStation Network", "PlayStation Network sign-in"));
	const std::wstring host = HostOf(url);
	if(!host.empty())
		title += L"  —  " + host;
	SetWindowTextW(hwnd_, title.c_str());
}

void PsnLoginWindow::Layout()
{
	if(!hwnd_ || !controller_)
		return;
	RECT bounds{};
	GetClientRect(hwnd_, &bounds);
	controller_->put_Bounds(bounds);
}

void PsnLoginWindow::BringToFront()
{
	if(hwnd_)
		SetForegroundWindow(hwnd_);
}

void PsnLoginWindow::Close()
{
	Finish(false, {});
}

void PsnLoginWindow::Finish(bool completed, const std::string &code)
{
	if(!hwnd_ && !controller_)
		return;
	++epoch_;
	if(webview_)
	{
		webview_->remove_NavigationStarting(navigationToken_);
		webview_->remove_SourceChanged(sourceToken_);
		webview_->remove_NewWindowRequested(newWindowToken_);
	}
	if(controller_)
		controller_->Close();
	webview_.reset();
	controller_.reset();
	if(hwnd_)
	{
		HWND window = hwnd_;
		hwnd_ = nullptr;
		SetWindowLongPtrW(window, GWLP_USERDATA, 0);
		DestroyWindow(window);
	}
	Done done = std::move(done_);
	done_ = nullptr;
	if(done)
		done(completed, code);
}

LRESULT CALLBACK PsnLoginWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(message == WM_NCCREATE)
	{
		auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}
	auto *self = reinterpret_cast<PsnLoginWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if(!self)
		return DefWindowProcW(hwnd, message, wParam, lParam);

	switch(message)
	{
		case WM_SIZE:
			self->Layout();
			return 0;
		case WM_SETFOCUS:
			if(self->controller_)
				self->controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
			return 0;
		case WM_TIMER:
			if(wParam == kQuietTimer)
				self->Finish(false, {});
			return 0;
		case WM_CLOSE:
			self->Finish(false, {});
			return 0;
		default:
			break;
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace psr
