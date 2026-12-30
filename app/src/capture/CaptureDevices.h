#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace psr {

/// Something Windows can take a moving picture from: a capture card, a webcam, or a program
/// that passes for one.
struct CaptureDevice
{
	/// What tells it from the others, kept with it: its place in Windows ("usb#vid_0fd9&..."),
	/// or the class of the program.
	std::string id;
	std::string name;
	/// The address of its driver, for Media Foundation. Empty for a program.
	std::string path;
	/// Its DirectShow name.
	std::string moniker;
	/// A guess: see LooksLikeCaptureCard.
	bool card = false;
};

/// All those there now. Nothing is opened: no camera lights up. Any thread with COM.
std::vector<CaptureDevice> ListCaptureDevices();

/// The one kept under this id, or the same model on another USB port when it was moved (and no
/// other of `taken` is that one). nullptr: not there.
const CaptureDevice *FindCaptureDevice(const std::vector<CaptureDevice> &devices, std::string_view id, std::string_view name,
		const std::vector<std::string> &taken = {});

/// A sound input of Windows.
struct CaptureSoundInput
{
	std::string id;
	std::string name;
	/// It is part of the same device as the pictures.
	bool ofCard = false;
};

/// The sound inputs there now, the card's own first.
std::vector<CaptureSoundInput> ListCaptureSounds(const CaptureDevice &device);

} // namespace psr
