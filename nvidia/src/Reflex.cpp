// NVIDIA Reflex for distalink_nvidia.dll: the driver's low-latency interface.
//
// Reflex is not an SDK of its own on Direct3D 11: it is a handful of functions of
// NVAPI, the interface every NVIDIA driver installs (nvapi64.dll, in the system
// folder). They are reached here the way NVIDIA's own nvapi64.lib reaches them --
// nvapi_QueryInterface with the function's number -- so that nothing has to be
// fetched or shipped for it: the declarations below are all there is.
//
// Those declarations (structures, numbers) follow NVIDIA's NVAPI SDK,
// https://github.com/NVIDIA/nvapi, which is distributed under the MIT licence:
//
//   SPDX-FileCopyrightText: Copyright (c) 2019-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
//   SPDX-License-Identifier: MIT
//
//   Permission is hereby granted, free of charge, to any person obtaining a
//   copy of this software and associated documentation files (the "Software"),
//   to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense,
//   and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in
//   all copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
//   THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//   FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//   DEALINGS IN THE SOFTWARE.
//
// The rest of this file is Distalink's own, under the MIT licence of
// nvidia/LICENSE.txt.
#include "Reflex.h"

#include <windows.h>

#include <format>
#include <string>
#include <utility>

namespace {

// ------------------------------------------------------------ NVAPI, as declared by NVIDIA

using NvStatus = int32_t;
constexpr NvStatus kNvOk = 0;

#pragma pack(push, 8)

struct NvSetSleepModeParams
{
	uint32_t version;
	uint8_t lowLatencyMode;       // low latency mode on / off
	uint8_t lowLatencyBoost;      // the card at its highest clock whatever the work
	uint32_t minimumIntervalUs;   // least time between pictures, 0: no limit
	uint8_t useMarkersToOptimize; // the markers may be used by the driver
	uint8_t useMinQueueTime;
	uint8_t reserved[30];
};

struct NvGetSleepStatusParams
{
	uint32_t version;
	uint8_t lowLatencyMode;   // on in the driver (the NVIDIA app can override the request)
	uint8_t fullscreenVrr;
	uint8_t controlPanelVsync;
	uint32_t sleepIntervalUs; // how long the driver last made the program wait
	uint8_t useGameSleep;     // the driver sees Sleep called
	uint8_t fullscreenIFlip;
	uint8_t frameGenMultiplier;
	uint8_t dynamicFrameGen;
	uint32_t dynamicFrameGenTargetUs;
	uint8_t reserved[114];
};

struct NvLatencyMarkerParams
{
	uint32_t version;
	uint64_t frameId;
	int32_t markerType;
	uint64_t reserved0;
	uint8_t reserved[56];
};

struct NvLatencyResultParams
{
	uint32_t version;
	struct FrameReport
	{
		uint64_t frameId;
		uint64_t inputSampleTime;
		uint64_t simStartTime;
		uint64_t simEndTime;
		uint64_t renderSubmitStartTime;
		uint64_t renderSubmitEndTime;
		uint64_t presentStartTime;
		uint64_t presentEndTime;
		uint64_t driverStartTime;
		uint64_t driverEndTime;
		uint64_t osRenderQueueStartTime;
		uint64_t osRenderQueueEndTime;
		uint64_t gpuRenderStartTime;
		uint64_t gpuRenderEndTime;
		uint32_t gpuActiveRenderTimeUs;
		uint32_t gpuFrameTimeUs;
		uint64_t cameraConstructedTime;
		uint32_t crossAdapterCopyTimeUs;
		uint32_t aiFrameTimeUs;
		uint8_t reserved[104];
	} frameReport[64];
	uint8_t reserved[32];
};

#pragma pack(pop)

// (the sizes NVIDIA's own header gives these structures: a slip here would have
// the driver refuse every call)
static_assert(sizeof(NvSetSleepModeParams) == 44);
static_assert(sizeof(NvGetSleepStatusParams) == 136);
static_assert(sizeof(NvLatencyMarkerParams) == 88);
static_assert(sizeof(NvLatencyResultParams::FrameReport) == 240);
static_assert(sizeof(NvLatencyResultParams) == 15400);

/// A structure's version, as NVAPI wants it: its size, and 1 for "the first layout".
template <typename T>
constexpr uint32_t Version()
{
	return static_cast<uint32_t>(sizeof(T)) | (1u << 16);
}

// The functions' numbers (nvapi_interface.h of the NVAPI SDK).
constexpr uint32_t kIdInitialize = 0x0150e828;
constexpr uint32_t kIdGetErrorMessage = 0x6c2d048c;
constexpr uint32_t kIdGetDriverVersion = 0x2926aaad;
constexpr uint32_t kIdGetSleepStatus = 0xaef96ca1;
constexpr uint32_t kIdSetSleepMode = 0xac1ca9e0;
constexpr uint32_t kIdSleep = 0x852cd1d2;
constexpr uint32_t kIdGetLatency = 0x1a587f9c;
constexpr uint32_t kIdSetLatencyMarker = 0xd9984c05;

using QueryInterfaceFn = void *(__cdecl *)(uint32_t id);
using InitializeFn = NvStatus(__cdecl *)();
using GetErrorMessageFn = NvStatus(__cdecl *)(NvStatus status, char text[64]);
using GetDriverVersionFn = NvStatus(__cdecl *)(uint32_t *version, char branch[64]);
using GetSleepStatusFn = NvStatus(__cdecl *)(IUnknown *device, NvGetSleepStatusParams *params);
using SetSleepModeFn = NvStatus(__cdecl *)(IUnknown *device, NvSetSleepModeParams *params);
using SleepFn = NvStatus(__cdecl *)(IUnknown *device);
using GetLatencyFn = NvStatus(__cdecl *)(IUnknown *device, NvLatencyResultParams *params);
using SetLatencyMarkerFn = NvStatus(__cdecl *)(IUnknown *device, NvLatencyMarkerParams *params);

// ------------------------------------------------------------------------- state
// One Direct3D device at a time, used from Distalink's render thread alone.

HMODULE library = nullptr;
bool initialised = false;
bool offered = false; // the driver has the functions Reflex needs
GetErrorMessageFn getErrorMessage = nullptr;
GetSleepStatusFn getSleepStatus = nullptr;
SetSleepModeFn setSleepMode = nullptr;
SleepFn sleepFn = nullptr;
GetLatencyFn getLatency = nullptr;
SetLatencyMarkerFn setLatencyMarker = nullptr;
// (15 kB: not on the stack of every call)
NvLatencyResultParams latency;
int reportedMarkerFailures = 0;

PsrNvLogFn logFunction = nullptr;
void *logUser = nullptr;

template <typename... Args>
void Log(int level, std::format_string<Args...> format, Args &&...args)
{
	if(logFunction)
		logFunction(logUser, level, std::format(format, std::forward<Args>(args)...).c_str());
}

std::string ErrorText(NvStatus status)
{
	char text[64] = {};
	if(getErrorMessage && getErrorMessage(status, text) == kNvOk && text[0])
	{
		text[63] = '\0';
		return std::format("{} ({})", text, status);
	}
	return std::format("error {}", status);
}

} // namespace

namespace psr_reflex {

int Open(PsrNvLogFn log, void *user)
{
	logFunction = log;
	logUser = user;
	// NVAPI is started once and stays so until the program ends: there is no
	// counterpart to this function. Stopping it (NvAPI_Unload) while the Direct3D
	// device it was used with still exists made the program die inside Direct3D
	// (an access violation in d3d11.dll) when everything was released at the end:
	// seen at the end of every run that used Reflex without NGX, and of none that
	// also used NGX, which keeps NVAPI started for itself.
	if(initialised)
		return offered ? 1 : 0;
	// The driver's own copy, from the system folder and nowhere else.
	if(!library)
		library = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if(!library)
	{
		Log(PSR_NV_LOG_INFO, "NVIDIA Reflex: the driver's interface (nvapi64.dll) is not on this system");
		return 0;
	}
	const auto query = reinterpret_cast<QueryInterfaceFn>(GetProcAddress(library, "nvapi_QueryInterface"));
	const auto initialize = query ? reinterpret_cast<InitializeFn>(query(kIdInitialize)) : nullptr;
	if(!initialize)
	{
		Log(PSR_NV_LOG_WARNING, "NVIDIA Reflex: the driver's interface has no entry point");
		return 0;
	}
	const NvStatus status = initialize();
	if(status != kNvOk)
	{
		Log(PSR_NV_LOG_INFO, "NVIDIA Reflex: the driver's interface did not start (error {})", status);
		return 0;
	}
	initialised = true;
	getErrorMessage = reinterpret_cast<GetErrorMessageFn>(query(kIdGetErrorMessage));
	getSleepStatus = reinterpret_cast<GetSleepStatusFn>(query(kIdGetSleepStatus));
	setSleepMode = reinterpret_cast<SetSleepModeFn>(query(kIdSetSleepMode));
	sleepFn = reinterpret_cast<SleepFn>(query(kIdSleep));
	getLatency = reinterpret_cast<GetLatencyFn>(query(kIdGetLatency));
	setLatencyMarker = reinterpret_cast<SetLatencyMarkerFn>(query(kIdSetLatencyMarker));
	reportedMarkerFailures = 0;

	uint32_t version = 0;
	char branch[64] = {};
	const auto getDriverVersion = reinterpret_cast<GetDriverVersionFn>(query(kIdGetDriverVersion));
	if(getDriverVersion && getDriverVersion(&version, branch) == kNvOk)
		Log(PSR_NV_LOG_INFO, "NVIDIA Reflex: driver {}.{:02}", version / 100, version % 100);
	offered = setSleepMode && sleepFn && getSleepStatus;
	if(!offered)
		Log(PSR_NV_LOG_INFO, "NVIDIA Reflex: this driver does not offer it (release 455 or later is needed)");
	return offered ? 1 : 0;
}

int SetMode(IUnknown *device, uint32_t flags, uint32_t minimumIntervalUs)
{
	if(!offered || !device)
		return 0;
	NvSetSleepModeParams params{};
	params.version = Version<NvSetSleepModeParams>();
	params.lowLatencyMode = (flags & PSR_NV_REFLEX_LOW_LATENCY) != 0;
	params.lowLatencyBoost = (flags & PSR_NV_REFLEX_BOOST) != 0;
	params.minimumIntervalUs = minimumIntervalUs;
	const NvStatus status = setSleepMode(device, &params);
	if(status != kNvOk)
	{
		// (switching it off on a device that is gone fails too, and is of no interest)
		if(flags != 0)
			Log(PSR_NV_LOG_WARNING, "NVIDIA Reflex: the driver refused the mode asked for: {}", ErrorText(status));
		return 0;
	}
	return 1;
}

int Sleep(IUnknown *device)
{
	if(!offered || !device)
		return 0;
	return sleepFn(device) == kNvOk ? 1 : 0;
}

int Marker(IUnknown *device, int marker, uint64_t frame)
{
	if(!offered || !setLatencyMarker || !device)
		return 0;
	NvLatencyMarkerParams params{};
	params.version = Version<NvLatencyMarkerParams>();
	params.frameId = frame;
	params.markerType = marker;
	const NvStatus status = setLatencyMarker(device, &params);
	if(status != kNvOk && reportedMarkerFailures++ < 3)
		Log(PSR_NV_LOG_WARNING, "NVIDIA Reflex: marker {} refused: {}", marker, ErrorText(status));
	return status == kNvOk ? 1 : 0;
}

int Status(IUnknown *device, PsrNvReflexStatus *status)
{
	if(!offered || !device || !status)
		return 0;
	NvGetSleepStatusParams params{};
	params.version = Version<NvGetSleepStatusParams>();
	if(getSleepStatus(device, &params) != kNvOk)
		return 0;
	status->lowLatency = params.lowLatencyMode;
	status->usesSleep = params.useGameSleep;
	status->fullscreenVrr = params.fullscreenVrr;
	status->controlPanelVsync = params.controlPanelVsync;
	status->sleepIntervalUs = params.sleepIntervalUs;
	return 1;
}

int Reports(IUnknown *device, PsrNvReflexReport *reports, int capacity)
{
	if(!offered || !getLatency || !device || !reports || capacity <= 0)
		return 0;
	latency = {};
	latency.version = Version<NvLatencyResultParams>();
	if(getLatency(device, &latency) != kNvOk)
		return 0;
	// The newest picture is the last of the 64; pictures the driver has not finished
	// with are all zeroes.
	int count = 0;
	for(int i = 0; i < 64 && count < capacity; i++)
	{
		const auto &from = latency.frameReport[i];
		if(from.frameId == 0 && from.gpuRenderEndTime == 0)
			continue;
		PsrNvReflexReport &to = reports[count++];
		to.frame = from.frameId;
		to.simStartUs = from.simStartTime;
		to.renderSubmitStartUs = from.renderSubmitStartTime;
		to.renderSubmitEndUs = from.renderSubmitEndTime;
		to.presentStartUs = from.presentStartTime;
		to.presentEndUs = from.presentEndTime;
		to.driverStartUs = from.driverStartTime;
		to.driverEndUs = from.driverEndTime;
		to.osQueueStartUs = from.osRenderQueueStartTime;
		to.osQueueEndUs = from.osRenderQueueEndTime;
		to.gpuStartUs = from.gpuRenderStartTime;
		to.gpuEndUs = from.gpuRenderEndTime;
		to.gpuActiveUs = from.gpuActiveRenderTimeUs;
		to.gpuFrameUs = from.gpuFrameTimeUs;
	}
	return count;
}

} // namespace psr_reflex
