#pragma once

#include <windows.h>

#include <wil/com.h>
#include <WebView2.h>

#include <functional>
#include <string>

namespace psr {

/// A separate window showing Sony's own sign-in page. The page is Sony's; this
/// program only watches the address for the final redirect, which carries a
/// one-time code. It never sees what is typed in the page. Main thread only.
class PsnLoginWindow
{
public:
	/// completed: Sony redirected back. code is empty when the sign-in was refused.
	using Done = std::function<void(bool completed, const std::string &code)>;

	PsnLoginWindow() = default;
	~PsnLoginWindow();
	PsnLoginWindow(const PsnLoginWindow &) = delete;
	PsnLoginWindow &operator=(const PsnLoginWindow &) = delete;

	bool Open(HINSTANCE instance, HWND owner, ICoreWebView2Environment *environment, const std::wstring &url, Done done);
	/// Same as the user closing the window.
	void Close();
	bool IsOpen() const { return hwnd_ != nullptr; }
	void BringToFront();
	/// The last window closed because Sony's page could not be shown, not because
	/// the user closed it (read from the Done callback).
	bool Failed() const { return failed_; }

private:
	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	void OnControllerCreated(HRESULT result, ICoreWebView2Controller *controller, uint64_t epoch);
	void Finish(bool completed, const std::string &code);
	void Layout();
	void UpdateTitle(const std::wstring &url);

	HWND hwnd_ = nullptr;
	std::wstring url_;
	Done done_;
	uint64_t epoch_ = 0;
	bool failed_ = false;
	wil::com_ptr<ICoreWebView2Controller> controller_;
	wil::com_ptr<ICoreWebView2> webview_;
	EventRegistrationToken navigationToken_{};
	EventRegistrationToken sourceToken_{};
	EventRegistrationToken newWindowToken_{};
};

} // namespace psr
