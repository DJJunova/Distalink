#include "ui/WebHost.h"

#include "util/Log.h"
#include "util/StartTrace.h"
#include "util/Strings.h"

#include <shlwapi.h>
#include <wrl.h>
#include <WebView2EnvironmentOptions.h>

using Microsoft::WRL::Callback;

namespace psr {

namespace {

constexpr wchar_t kHostName[] = L"distalink.app";
constexpr wchar_t kOrigin[] = L"https://distalink.app/";

constexpr wchar_t kStartTraceScript[] = LR"JS((() => {
  const steps = [];
  const note = (what, at) => steps.push({ what, at });
  for (const type of ['paint', 'largest-contentful-paint']) {
    new PerformanceObserver((list) => {
      for (const e of list.getEntries()) {
        const el = e.element;
        note(e.name || `painted ${e.size} px2: ${el ? `${el.tagName}.${el.className} "${(el.textContent || '').trim().slice(0, 30)}"` : '?'}`, e.startTime);
      }
    }).observe({ type, buffered: true });
  }
  document.addEventListener('DOMContentLoaded', () => note('document read', performance.now()));
  setTimeout(() => {
    const files = performance.getEntriesByType('resource');
    const kinds = {};
    for (const f of files) {
      const kind = /\.(\w+)$/.exec(f.name)?.[1] || 'other';
      const k = kinds[kind] ||= { n: 0, from: 1e9, to: 0 };
      k.n += 1; k.from = Math.min(k.from, f.startTime); k.to = Math.max(k.to, f.responseEnd);
    }
    for (const [kind, k] of Object.entries(kinds)) { note(`first of ${k.n} ${kind} asked for`, k.from); note(`last of ${k.n} ${kind} there`, k.to); }
    note('address opened', 0);
    steps.sort((a, b) => a.at - b.at);
    window.chrome.webview.postMessage({ id: 0, cmd: 'dev.start', args: { origin: performance.timeOrigin, steps } });
  }, 1200);
})();)JS";

bool IsAppUrl(const wchar_t *uri)
{
	if(!uri)
		return false;
	return wcsncmp(uri, kOrigin, wcslen(kOrigin)) == 0 || wcscmp(uri, L"about:blank") == 0;
}

} // namespace

WebHost::~WebHost()
{
	Destroy();
}

bool WebHost::Create(HWND parent, const Options &options, std::function<void(bool)> onReady)
{
	parent_ = parent;
	options_ = options;
	onReady_ = std::move(onReady);
	destroyed_ = false;

	// Transparent from the very first frame (AARRGGBB), before any page exists.
	SetEnvironmentVariableW(L"WEBVIEW2_DEFAULT_BACKGROUND_COLOR", L"00000000");

	auto environmentOptions = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
	// The interface is local and trusted; the first four features only add background work.
	// SkiaGraphite is the newer of the browser's two ways to draw a page. For this one it
	// makes no picture sooner and takes far more: measured on the settings, 442 MB reserved
	// and 265 MB of video memory with it, 289 and 123 with the other.
	std::wstring arguments = L"--disable-features=msSmartScreenProtection,msWebOOUI,msPdfOOUI,OverscrollHistoryNavigation,SkiaGraphite";
	if(options_.renderWhenCovered)
		arguments += L",CalculateNativeWinOcclusion";
	arguments += L" --disable-background-networking --no-first-run";
	environmentOptions->put_AdditionalBrowserArguments(arguments.c_str());

	HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, options_.userDataDir.c_str(), environmentOptions.Get(),
			Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
					[this](HRESULT result, ICoreWebView2Environment *environment) -> HRESULT {
						return OnEnvironmentCreated(result, environment);
					})
					.Get());
	if(FAILED(hr))
	{
		LogError("web", "WebView2 runtime not available: {}", HresultText(hr));
		return false;
	}
	return true;
}

HRESULT WebHost::OnEnvironmentCreated(HRESULT result, ICoreWebView2Environment *environment)
{
	if(destroyed_)
		return S_OK;
	if(FAILED(result) || !environment)
	{
		LogError("web", "WebView2 environment creation failed: {}", HresultText(result));
		if(onReady_)
			onReady_(false);
		return S_OK;
	}
	environment_ = environment;
	StartTrace("browser environment there");

	wil::unique_cotaskmem_string version;
	if(SUCCEEDED(environment_->get_BrowserVersionString(&version)) && version)
		LogInfo("web", "WebView2 runtime {}", Narrow(version.get()));

	HRESULT hr = environment_->CreateCoreWebView2Controller(parent_,
			Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
					[this](HRESULT controllerResult, ICoreWebView2Controller *controller) -> HRESULT {
						return OnControllerCreated(controllerResult, controller);
					})
					.Get());
	if(FAILED(hr))
	{
		LogError("web", "WebView2 controller request failed: {}", HresultText(hr));
		if(onReady_)
			onReady_(false);
	}
	return S_OK;
}

HRESULT WebHost::OnControllerCreated(HRESULT result, ICoreWebView2Controller *controller)
{
	if(destroyed_)
		return S_OK;
	if(FAILED(result) || !controller)
	{
		LogError("web", "WebView2 controller creation failed: {}", HresultText(result));
		if(onReady_)
			onReady_(false);
		return S_OK;
	}
	controller_ = controller;
	StartTrace("page's view there");
	controller_->get_CoreWebView2(&webview_);
	if(!webview_)
	{
		if(onReady_)
			onReady_(false);
		return S_OK;
	}

	Configure();

	RECT bounds;
	GetClientRect(parent_, &bounds);
	controller_->put_Bounds(bounds);
	controller_->put_IsVisible(TRUE);
	webview_->Navigate(options_.startUrl.c_str());
	StartTrace("page asked for");
	LogDebug("web", "The interface's view is ready; loading the page");

	if(onReady_)
		onReady_(true);
	return S_OK;
}

void WebHost::Configure()
{
	if(auto controller2 = controller_.try_query<ICoreWebView2Controller2>())
	{
		COREWEBVIEW2_COLOR transparent{ 0, 0, 0, 0 };
		controller2->put_DefaultBackgroundColor(transparent);
	}

	wil::com_ptr<ICoreWebView2Settings> settings;
	if(SUCCEEDED(webview_->get_Settings(&settings)) && settings)
	{
		settings->put_IsScriptEnabled(TRUE);
		settings->put_IsWebMessageEnabled(TRUE);
		settings->put_AreDefaultScriptDialogsEnabled(FALSE);
		settings->put_IsStatusBarEnabled(FALSE);
		settings->put_IsZoomControlEnabled(FALSE);
		settings->put_IsBuiltInErrorPageEnabled(FALSE);
		settings->put_AreDevToolsEnabled(options_.devTools ? TRUE : FALSE);
		settings->put_AreDefaultContextMenusEnabled(options_.devTools ? TRUE : FALSE);
		if(auto settings3 = settings.try_query<ICoreWebView2Settings3>())
			settings3->put_AreBrowserAcceleratorKeysEnabled(options_.devTools ? TRUE : FALSE);
		if(auto settings4 = settings.try_query<ICoreWebView2Settings4>())
		{
			settings4->put_IsGeneralAutofillEnabled(FALSE);
			settings4->put_IsPasswordAutosaveEnabled(FALSE);
		}
		if(auto settings5 = settings.try_query<ICoreWebView2Settings5>())
			settings5->put_IsPinchZoomEnabled(FALSE);
		if(auto settings6 = settings.try_query<ICoreWebView2Settings6>())
			settings6->put_IsSwipeNavigationEnabled(FALSE);
		// Lets the page mark its top bar as the window caption (app-region: drag).
		if(auto settings9 = settings.try_query<ICoreWebView2Settings9>())
			settings9->put_IsNonClientRegionSupportEnabled(TRUE);
	}

	// (development aid: the page tells when its own steps happened, see StartTrace)
	if(StartTraceOn())
		webview_->AddScriptToExecuteOnDocumentCreated(kStartTraceScript, nullptr);

	if(auto webview3 = webview_.try_query<ICoreWebView2_3>())
	{
		HRESULT hr = webview3->SetVirtualHostNameToFolderMapping(kHostName, options_.uiDir.c_str(),
				COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
		if(FAILED(hr))
			LogError("web", "Cannot map the interface folder: {}", HresultText(hr));
	}

	webview_->add_WebMessageReceived(
			Callback<ICoreWebView2WebMessageReceivedEventHandler>(
					[this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
						// Only our own pages may talk to the host.
						wil::unique_cotaskmem_string source;
						if(FAILED(args->get_Source(&source)) || !IsAppUrl(source.get()))
							return S_OK;
						wil::unique_cotaskmem_string json;
						if(SUCCEEDED(args->get_WebMessageAsJson(&json)) && json && onMessage_)
							onMessage_(Narrow(json.get()));
						return S_OK;
					})
					.Get(),
			&messageToken_);

	webview_->add_NavigationStarting(
			Callback<ICoreWebView2NavigationStartingEventHandler>(
					[](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
						wil::unique_cotaskmem_string uri;
						if(SUCCEEDED(args->get_Uri(&uri)) && !IsAppUrl(uri.get()))
						{
							LogWarn("web", "Blocked navigation to {}", Narrow(uri.get()));
							args->put_Cancel(TRUE);
						}
						return S_OK;
					})
					.Get(),
			&navigationToken_);

	webview_->add_NewWindowRequested(
			Callback<ICoreWebView2NewWindowRequestedEventHandler>(
					[](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
						args->put_Handled(TRUE);
						return S_OK;
					})
					.Get(),
			&newWindowToken_);

	webview_->add_PermissionRequested(
			Callback<ICoreWebView2PermissionRequestedEventHandler>(
					[](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *args) -> HRESULT {
						args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
						return S_OK;
					})
					.Get(),
			&permissionToken_);

	webview_->add_ProcessFailed(
			Callback<ICoreWebView2ProcessFailedEventHandler>(
					[this](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) -> HRESULT {
						COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
						args->get_ProcessFailedKind(&kind);
						LogError("web", "WebView2 process failed (kind {})", static_cast<int>(kind));
						if(kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED)
						{
							if(onFailure_)
								onFailure_(Failure::BrowserExited);
						}
						else if(kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED
								|| kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE)
						{
							// The video keeps running natively; only the interface restarts.
							Reload();
							if(onFailure_)
								onFailure_(Failure::RendererExited);
						}
						return S_OK;
					})
					.Get(),
			&processFailedToken_);
}

void WebHost::Destroy()
{
	destroyed_ = true;
	if(webview_)
	{
		webview_->remove_WebMessageReceived(messageToken_);
		webview_->remove_NavigationStarting(navigationToken_);
		webview_->remove_NewWindowRequested(newWindowToken_);
		webview_->remove_PermissionRequested(permissionToken_);
		webview_->remove_ProcessFailed(processFailedToken_);
	}
	if(controller_)
		controller_->Close();
	webview_.reset();
	controller_.reset();
	environment_.reset();
}

void WebHost::SetMessageHandler(std::function<void(const std::string &)> handler)
{
	onMessage_ = std::move(handler);
}

void WebHost::SetFailureHandler(std::function<void(Failure)> handler)
{
	onFailure_ = std::move(handler);
}

void WebHost::PostJson(const std::string &json)
{
	if(webview_)
		webview_->PostWebMessageAsJson(Widen(json).c_str());
}

void WebHost::SetBounds(const RECT &bounds)
{
	if(controller_)
		controller_->put_Bounds(bounds);
}

void WebHost::SetVisible(bool visible)
{
	if(controller_)
		controller_->put_IsVisible(visible ? TRUE : FALSE);
}

void WebHost::SetMemoryLow(bool low)
{
	if(!webview_)
		return;
	if(auto webview19 = webview_.try_query<ICoreWebView2_19>())
		webview19->put_MemoryUsageTargetLevel(low ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
}

void WebHost::Focus()
{
	if(controller_)
		controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void WebHost::Reload()
{
	if(webview_)
		webview_->Reload();
}

void WebHost::OpenDevTools()
{
	if(webview_ && options_.devTools)
		webview_->OpenDevToolsWindow();
}

void WebHost::MapFolder(const std::wstring &hostName, const std::wstring &folder)
{
	if(!webview_)
		return;
	auto webview3 = webview_.try_query<ICoreWebView2_3>();
	if(!webview3)
		return;
	webview3->ClearVirtualHostNameToFolderMapping(hostName.c_str());
	if(folder.empty())
		return;
	HRESULT hr = webview3->SetVirtualHostNameToFolderMapping(hostName.c_str(), folder.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
	if(FAILED(hr))
		LogWarn("web", "Cannot map {}: {}", Narrow(hostName), HresultText(hr));
}

void WebHost::CapturePreview(const std::wstring &file, std::function<void(bool)> done)
{
	wil::com_ptr<IStream> stream;
	if(!webview_ || FAILED(SHCreateStreamOnFileEx(file.c_str(), STGM_READWRITE | STGM_CREATE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream)))
	{
		if(done)
			done(false);
		return;
	}
	HRESULT hr = webview_->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.get(),
			Callback<ICoreWebView2CapturePreviewCompletedHandler>([stream, done](HRESULT result) -> HRESULT {
				stream->Commit(STGC_DEFAULT);
				if(done)
					done(SUCCEEDED(result));
				return S_OK;
			}).Get());
	if(FAILED(hr) && done)
		done(false);
}

void WebHost::ExecuteScript(const std::wstring &script)
{
	if(webview_)
		webview_->ExecuteScript(script.c_str(), nullptr);
}

void WebHost::ClearCookies()
{
	if(!webview_)
		return;
	auto webview13 = webview_.try_query<ICoreWebView2_13>();
	if(!webview13)
		return;
	wil::com_ptr<ICoreWebView2Profile> profile;
	if(FAILED(webview13->get_Profile(&profile)) || !profile)
		return;
	if(auto profile2 = profile.try_query<ICoreWebView2Profile2>())
		profile2->ClearBrowsingData(COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES, nullptr);
}

} // namespace psr
