#include "ui/InputShield.h"

#include <windowsx.h>

namespace psr {

namespace {
constexpr wchar_t kClassName[] = L"DistalinkInputShield";
}

InputShield::~InputShield()
{
	Destroy();
}

bool InputShield::Create(HINSTANCE instance, HWND parent, PointerHandler onPointer)
{
	parent_ = parent;
	onPointer_ = std::move(onPointer);

	WNDCLASSEXW windowClass{ sizeof(WNDCLASSEXW) };
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = instance;
	windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	windowClass.lpszClassName = kClassName;
	RegisterClassExW(&windowClass);

	// Layered with an alpha of 1: nothing to see, but it takes the mouse.
	hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kClassName, L"", WS_CHILD, 0, 0, 16, 16, parent_, nullptr, instance, this);
	if(!hwnd_)
		return false;
	SetLayeredWindowAttributes(hwnd_, 0, 1, LWA_ALPHA);
	return true;
}

void InputShield::Destroy()
{
	if(hwnd_)
	{
		SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
		DestroyWindow(hwnd_);
		hwnd_ = nullptr;
	}
	visible_ = false;
}

void InputShield::Show(bool hidePointer)
{
	if(!hwnd_)
		return;
	hidePointer_ = hidePointer;
	visible_ = true;
	RECT client{};
	GetClientRect(parent_, &client);
	SetWindowPos(hwnd_, HWND_TOP, 0, 0, client.right, client.bottom, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	// Apply the pointer shape right away, without waiting for a mouse move.
	POINT cursor{};
	if(GetCursorPos(&cursor))
		SetCursorPos(cursor.x, cursor.y);
}

void InputShield::Hide()
{
	if(!hwnd_ || !visible_)
		return;
	visible_ = false;
	ShowWindow(hwnd_, SW_HIDE);
}

void InputShield::Layout()
{
	if(!hwnd_ || !visible_)
		return;
	RECT client{};
	GetClientRect(parent_, &client);
	SetWindowPos(hwnd_, nullptr, 0, 0, client.right, client.bottom, SWP_NOACTIVATE | SWP_NOZORDER);
}

LRESULT CALLBACK InputShield::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(message == WM_NCCREATE)
	{
		auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}
	auto *self = reinterpret_cast<InputShield *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if(!self)
		return DefWindowProcW(hwnd, message, wParam, lParam);

	switch(message)
	{
		case WM_SETCURSOR:
			if(LOWORD(lParam) == HTCLIENT)
			{
				SetCursor(self->hidePointer_ ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
				return TRUE;
			}
			break;
		case WM_MOUSEMOVE:
			if(self->onPointer_)
			{
				RECT client{};
				GetClientRect(hwnd, &client);
				if(client.right > 0 && client.bottom > 0)
				{
					self->onPointer_(static_cast<float>(GET_X_LPARAM(lParam)) / static_cast<float>(client.right),
							static_cast<float>(GET_Y_LPARAM(lParam)) / static_cast<float>(client.bottom));
				}
			}
			return 0;
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT paint;
			BeginPaint(hwnd, &paint);
			EndPaint(hwnd, &paint);
			return 0;
		}
		default:
			break;
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace psr
