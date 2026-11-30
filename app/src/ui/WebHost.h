#pragma once

#include <windows.h>

#include <wil/com.h>
#include <WebView2.h>

#include <functional>
#include <string>

namespace psr {

/// Hosts the web interface (WebView2) as a child of the main window.
/// The page background is transparent, so the Direct3D video drawn on the
/// parent window shows through wherever the interface paints nothing.
/// Main thread only.
class WebHost
{
public:
	struct Options
	{
		std::wstring userDataDir;
		std::wstring uiDir;
		std::wstring startUrl = L"https://distalink.app/index.html";
		bool devTools = false;
		/// Keeps the page rendering while the window is covered (automated checks).
		bool renderWhenCovered = false;
	};

	enum class Failure { RendererExited, BrowserExited };

	WebHost() = default;
	~WebHost();
	WebHost(const WebHost &) = delete;
	WebHost &operator=(const WebHost &) = delete;

	/// Asynchronous. onReady(false) reports that WebView2 could not be created.
	bool Create(HWND parent, const Options &options, std::function<void(bool)> onReady);
	void Destroy();

	/// JSON text of every message the page posts.
	void SetMessageHandler(std::function<void(const std::string &)> handler);
	/// The page process died. RendererExited is recovered here (reload);
	/// BrowserExited requires the owner to Destroy and Create again.
	void SetFailureHandler(std::function<void(Failure)> handler);

	void PostJson(const std::string &json);
	void SetBounds(const RECT &bounds);
	void SetVisible(bool visible);
	void Focus();
	void Reload();
	void OpenDevTools();
	bool Ready() const { return webview_ != nullptr; }
	/// The first step of Create is over, well or badly: the browser has been
	/// asked for the page's view (or will never be). The application lets that
	/// step complete before it sets the rest of itself up, so that the browser
	/// starts during that time instead of after it.
	bool EnvironmentSettled() const { return environmentSettled_; }

	/// Serves a local folder to the page as https://<hostName>/ (pictures only:
	/// those pages cannot talk to the host). An empty folder removes the mapping.
	void MapFolder(const std::wstring &hostName, const std::wstring &folder);
	/// Forgets the cookies of every site (used when signing out of PSN).
	void ClearCookies();
	/// Saves a picture of the page as PNG (development checks).
	void CapturePreview(const std::wstring &file, std::function<void(bool)> done);
	/// Runs a script in the page (development checks).
	void ExecuteScript(const std::wstring &script);

	ICoreWebView2Environment *Environment() const { return environment_.get(); }

private:
	HRESULT OnEnvironmentCreated(HRESULT result, ICoreWebView2Environment *environment);
	HRESULT OnControllerCreated(HRESULT result, ICoreWebView2Controller *controller);
	void Configure();

	HWND parent_ = nullptr;
	Options options_;
	std::function<void(bool)> onReady_;
	std::function<void(const std::string &)> onMessage_;
	std::function<void(Failure)> onFailure_;

	wil::com_ptr<ICoreWebView2Environment> environment_;
	wil::com_ptr<ICoreWebView2Controller> controller_;
	wil::com_ptr<ICoreWebView2> webview_;
	EventRegistrationToken messageToken_{};
	EventRegistrationToken navigationToken_{};
	EventRegistrationToken newWindowToken_{};
	EventRegistrationToken permissionToken_{};
	EventRegistrationToken processFailedToken_{};
	bool destroyed_ = false;
	bool environmentSettled_ = false;
};

} // namespace psr
