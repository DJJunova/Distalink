#pragma once

#include <windows.h>

#include <functional>

namespace psr {

/// Runs work on the thread that owns the window and the application state.
/// Every other thread (network, decoder, input) hands results over through
/// Post instead of touching that state directly.
namespace MainThread {

/// message: a WM_APP value the window procedure forwards to Drain().
void Init(HWND window, UINT message);
void Shutdown();
bool IsCurrent();
/// Safe from any thread, also after Shutdown (the task is then dropped).
void Post(std::function<void()> task);
/// Runs the queued tasks. Called by the window procedure.
void Drain();

} // namespace MainThread

} // namespace psr
