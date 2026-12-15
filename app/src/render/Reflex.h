#pragma once

#include "psr_nvidia.h"

#include <windows.h>

#include <d3d11.h>

namespace psr {

/// NVIDIA Reflex: the driver's low-latency interface, through Distalink's optional
/// NVIDIA module (nvidia/include/psr_nvidia.h). It does not need NVIDIA NGX: the
/// module is loaded, nothing of DLSS or RTX Video is started for it.
///
/// What it is here. Reflex was made for games, where it does two things: it holds
/// the game back so that the graphics card never has pictures queued behind the
/// one it is drawing, and ("Boost") it keeps the card at its highest clock although
/// it idles between pictures. A stream's pictures come from the console at their
/// own pace and Distalink already shows each as soon as the card has made it, so
/// there is no queue to empty; what counts for it is the clock, which the driver
/// otherwise lets fall to a fraction of its top (the card does a few milliseconds
/// of work per picture and looks idle to it).
///
/// All calls on the render thread. Sleep is called without the Direct3D device lock
/// (the driver may hold the caller back in it); the others with or without it.
class Reflex
{
public:
	Reflex() = default;
	~Reflex();
	Reflex(const Reflex &) = delete;
	Reflex &operator=(const Reflex &) = delete;

	/// Loads the module (once per run) and the driver's interface. false: no module,
	/// no NVIDIA driver, or a driver that does not offer Reflex on this device.
	bool Open(ID3D11Device *device);
	void Close();
	bool Opened() const { return device_ != nullptr; }

	/// flags: PSR_NV_REFLEX_*; 0 switches everything off (the card manages its clock
	/// by itself again). minimumIntervalUs: the least time the driver leaves between
	/// two pictures; always 0 here but for a test, the stream sets the pace. Both
	/// hold until changed.
	bool SetMode(uint32_t flags, uint32_t minimumIntervalUs = 0);
	/// Once per picture, before it begins.
	void Sleep();
	/// One of PSR_NV_REFLEX_*_START / _END for the picture of that number.
	void Marker(int marker, uint64_t frame);
	bool ReadStatus(PsrNvReflexStatus &status);
	/// The pictures the driver has finished with, oldest first (64 at most).
	int ReadReports(PsrNvReflexReport *reports, int capacity);

private:
	const PsrNvidiaApi *api_ = nullptr;
	ID3D11Device *device_ = nullptr;
};

} // namespace psr
