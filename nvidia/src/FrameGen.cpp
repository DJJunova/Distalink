// NVIDIA Video Frame Generation for distalink_nvidia.dll: pictures between two pictures of a
// video, made by a neural network of NVIDIA's (Video Effects SDK, GeForce RTX 40 series and
// later). Unlike DLSS Frame Generation, which is made for games and wants their depth and
// their exact motion, it works from the two pictures alone.
//
// Nothing of that SDK is in this file, in this module or shipped with either. The four
// libraries it runs on (NVVideoEffects.dll, NVCVImage.dll, nvVFXVideoFrameGeneration.dll,
// cudart64_12.dll) are NVIDIA's, under NVIDIA's own licence: whoever wants them has Distalink
// fetch them from NVIDIA's server, and they are found at run time in the folder it kept them
// in. What this file knows of their interface follows the headers NVIDIA distributes under the
// MIT licence (https://github.com/NVIDIA-Maxine/Maxine-VFX-SDK, nvvfx/include: nvCVStatus.h,
// nvCVImage.h, nvVideoEffects.h; https://github.com/NVIDIA-Maxine/VFX-SDK-Samples):
//
//   Copyright (c) 2020-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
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
// The rest of this file is Distalink's own, under the MIT licence of nvidia/LICENSE.txt.
#include "FrameGen.h"

#include <windows.h>

#include <dxgi1_2.h>

#include <format>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

// ------------------------------------------------ the interface, as NVIDIA's headers give it

using NvStatus = int; // NvCV_Status: 0 is success
using NvStream = struct CUstream_st *;
using NvEffect = struct NvVFX_Object *;

struct NvImage // NvCVImage
{
	unsigned int width = 0;
	unsigned int height = 0;
	int pitch = 0;
	int pixelFormat = 0;
	int componentType = 0;
	unsigned char pixelBytes = 0;
	unsigned char componentBytes = 0;
	unsigned char numComponents = 0;
	unsigned char planar = 0;
	unsigned char gpuMem = 0;
	unsigned char colorspace = 0;
	unsigned char reserved[2] = {};
	void *pixels = nullptr;
	void *deletePtr = nullptr;
	void (*deleteProc)(void *) = nullptr;
	unsigned long long bufferBytes = 0;
};

constexpr unsigned kChunky = 0; // NVCV_CHUNKY: the components of a pixel side by side
constexpr unsigned kOnCard = 1; // NVCV_GPU
constexpr char kEffect[] = "VideoFrameGeneration";

/// NVIDIA's libraries, loaded once and kept until the program ends (the CUDA runtime does
/// not take being unloaded well).
struct Libraries
{
	bool loaded = false;
	std::wstring folder;
	std::string version;

	NvStatus (*GetVersion)(unsigned *) = nullptr;
	NvStatus (*CreateEffect)(const char *, NvEffect *) = nullptr;
	void (*DestroyEffect)(NvEffect) = nullptr;
	NvStatus (*SetU32)(NvEffect, const char *, unsigned) = nullptr;
	NvStatus (*SetF32)(NvEffect, const char *, float) = nullptr;
	NvStatus (*SetCudaStream)(NvEffect, const char *, NvStream) = nullptr;
	NvStatus (*SetImage)(NvEffect, const char *, NvImage *) = nullptr;
	NvStatus (*Run)(NvEffect, int) = nullptr;
	NvStatus (*Load)(NvEffect) = nullptr;
	NvStatus (*StreamCreate)(NvStream *) = nullptr;
	NvStatus (*StreamDestroy)(NvStream) = nullptr;
	NvStatus (*StreamSynchronize)(NvStream) = nullptr;
	NvStatus (*ImageAlloc)(NvImage *, unsigned, unsigned, int, int, unsigned, unsigned, unsigned) = nullptr;
	void (*ImageDealloc)(NvImage *) = nullptr;
	NvStatus (*ImageTransfer)(const NvImage *, NvImage *, float, NvStream, NvImage *) = nullptr;
	NvStatus (*ImageFromD3D11)(NvImage *, ID3D11Texture2D *) = nullptr;
	NvStatus (*ImageMap)(NvImage *, NvStream) = nullptr;
	NvStatus (*ImageUnmap)(NvImage *, NvStream) = nullptr;
	NvStatus (*FromD3DFormat)(DXGI_FORMAT, int *, int *, unsigned char *) = nullptr;
	const char *(*ErrorText)(NvStatus) = nullptr;
	// (the CUDA runtime's own: which of its devices is the card Direct3D works on, and that
	// one chosen for the calling thread)
	int (*DeviceOfAdapter)(int *, IDXGIAdapter *) = nullptr;
	int (*SetDevice)(int) = nullptr;
};

std::mutex librariesMutex;
Libraries libraries;

template <typename Function>
bool Find(HMODULE module, const char *name, Function &function)
{
	function = reinterpret_cast<Function>(GetProcAddress(module, name));
	return function != nullptr;
}

/// true: the libraries of that folder are there. Otherwise `why` says what was missing.
bool LoadLibraries(const std::wstring &folder, std::string &why)
{
	std::lock_guard lock(librariesMutex);
	if(libraries.loaded)
		return true;
	const wchar_t *const names[] = { L"cudart64_12.dll", L"NVCVImage.dll", L"NVVideoEffects.dll", L"nvVFXVideoFrameGeneration.dll" };
	HMODULE modules[4] = {};
	for(int i = 0; i < 4; i++)
	{
		// (each by its full path, in the order they need each other: what one needs of the
		// others is then found among those already loaded, and nothing else is ever looked
		// for in that folder, which is the user's to write in)
		modules[i] = LoadLibraryExW((folder + L"\\" + names[i]).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if(!modules[i])
		{
			std::string name;
			for(const wchar_t *c = names[i]; *c; c++)
				name += static_cast<char>(*c);
			why = std::format("{} could not be loaded (error {})", name, GetLastError());
			return false;
		}
	}
	Libraries found;
	const HMODULE cuda = modules[0], image = modules[1], effects = modules[2];
	const bool whole = Find(effects, "NvVFX_GetVersion", found.GetVersion) && Find(effects, "NvVFX_CreateEffect", found.CreateEffect)
			&& Find(effects, "NvVFX_DestroyEffect", found.DestroyEffect) && Find(effects, "NvVFX_SetU32", found.SetU32)
			&& Find(effects, "NvVFX_SetF32", found.SetF32) && Find(effects, "NvVFX_SetCudaStream", found.SetCudaStream)
			&& Find(effects, "NvVFX_SetImage", found.SetImage) && Find(effects, "NvVFX_Run", found.Run) && Find(effects, "NvVFX_Load", found.Load)
			&& Find(effects, "NvVFX_CudaStreamCreate", found.StreamCreate) && Find(effects, "NvVFX_CudaStreamDestroy", found.StreamDestroy)
			&& Find(effects, "NvVFX_CudaStreamSynchronize", found.StreamSynchronize) && Find(image, "NvCVImage_Alloc", found.ImageAlloc)
			&& Find(image, "NvCVImage_Dealloc", found.ImageDealloc) && Find(image, "NvCVImage_Transfer", found.ImageTransfer)
			&& Find(image, "NvCVImage_InitFromD3D11Texture", found.ImageFromD3D11) && Find(image, "NvCVImage_MapResource", found.ImageMap)
			&& Find(image, "NvCVImage_UnmapResource", found.ImageUnmap) && Find(image, "NvCVImage_FromD3DFormat", found.FromD3DFormat)
			&& Find(image, "NvCV_GetErrorStringFromCode", found.ErrorText) && Find(cuda, "cudaD3D11GetDevice", found.DeviceOfAdapter)
			&& Find(cuda, "cudaSetDevice", found.SetDevice);
	if(!whole)
	{
		why = "these libraries are not the version this module was made for";
		return false;
	}
	unsigned version = 0;
	found.GetVersion(&version);
	found.version = std::format("{}.{}.{}", version >> 24, (version >> 16) & 255, (version >> 8) & 255);
	found.folder = folder;
	found.loaded = true;
	libraries = found;
	return true;
}

} // namespace

/// One network, for pictures of one size and format.
struct PsrNvFrameGen
{
	PsrNvLogFn log = nullptr;
	void *logUser = nullptr;
	int cudaDevice = 0;
	NvStream stream = nullptr;
	NvEffect effect = nullptr;
	int width = 0;
	int height = 0;
	NvImage pictures[2]; // the two pictures of the pair, on the card, in turn
	NvImage result;      // what the network writes
	NvImage scratch;
	int newest = 0;      // which of the two holds the current picture
	bool haveNewest = false;
	bool pairSet = false;
	/// Direct3D textures CUDA knows, each registered the first time it is seen.
	struct Known
	{
		ID3D11Texture2D *texture = nullptr;
		NvImage image;
	};
	std::vector<Known *> known;
	/// What the caller's pictures go through on their way to CUDA. They are never shared with it
	/// themselves: a texture RTX Video writes to gets nothing new any more once CUDA knows it, and
	/// the stream stays on that picture for good (measured, without any error from either).
	ID3D11Texture2D *incoming = nullptr;
	ID3D11DeviceContext *context = nullptr;
	bool failed = false;

	void Say(int level, const std::string &text) const
	{
		if(log)
			log(logUser, level, text.c_str());
	}

	/// true: it worked. Otherwise said once, and nothing more is asked of this network.
	bool Good(NvStatus status, const char *what)
	{
		if(status == 0)
			return true;
		if(!failed)
			Say(PSR_NV_LOG_WARNING, std::format("NVIDIA Video Frame Generation: {} failed: {} ({})", what, libraries.ErrorText(status), status));
		failed = true;
		return false;
	}

	NvImage *Register(ID3D11Texture2D *texture)
	{
		for(Known *entry : known)
		{
			if(entry->texture == texture)
				return &entry->image;
		}
		// (a window's pictures come in a few textures, the same ones over and over; more
		// than that is a caller that makes new ones: the oldest is let go)
		if(known.size() >= 8)
		{
			Forget(known.front());
			known.erase(known.begin());
		}
		Known *entry = new Known;
		if(!Good(libraries.ImageFromD3D11(&entry->image, texture), "sharing a picture with CUDA"))
		{
			delete entry;
			return nullptr;
		}
		texture->AddRef();
		entry->texture = texture;
		known.push_back(entry);
		return &entry->image;
	}

	void Forget(Known *entry)
	{
		libraries.ImageDealloc(&entry->image);
		entry->texture->Release();
		delete entry;
	}

	/// A picture from Direct3D into one of the pair's, or the network's result back to it. The
	/// card does it in order with the drawing asked of it before and after; nobody waits.
	bool Copy(ID3D11Texture2D *texture, NvImage &image, bool toDirect3D)
	{
		NvImage *shared = Register(texture);
		if(!shared || !Good(libraries.ImageMap(shared, stream), "handing a picture over"))
			return false;
		const NvStatus copied = toDirect3D ? libraries.ImageTransfer(&image, shared, 1.0f, stream, &scratch) : libraries.ImageTransfer(shared, &image, 1.0f, stream, &scratch);
		const NvStatus back = libraries.ImageUnmap(shared, stream);
		return Good(copied, "copying a picture") && Good(back, "handing a picture back");
	}

	/// One of the caller's pictures, into one of the pair's.
	bool Take(ID3D11Texture2D *picture, NvImage &image)
	{
		context->CopyResource(incoming, picture);
		return Copy(incoming, image, false);
	}
};

namespace psr_framegen {

PsrNvFrameGen *Create(ID3D11Device *device, const wchar_t *folder, int width, int height, int tenBit, int mode, PsrNvLogFn log, void *logUser)
{
	if(!device || !folder || width < 32 || height < 32)
		return nullptr;
	PsrNvFrameGen *generator = new PsrNvFrameGen;
	generator->log = log;
	generator->logUser = logUser;
	std::string why;
	if(!LoadLibraries(folder, why))
	{
		generator->Say(PSR_NV_LOG_WARNING, "NVIDIA Video Frame Generation: " + why);
		delete generator;
		return nullptr;
	}
	// The card Direct3D works on, as CUDA numbers it.
	IDXGIDevice *dxgiDevice = nullptr;
	IDXGIAdapter *adapter = nullptr;
	int cuda = 0;
	bool ok = SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDevice))) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter));
	ok = ok && libraries.DeviceOfAdapter(&cuda, adapter) == 0 && libraries.SetDevice(cuda) == 0;
	if(adapter)
		adapter->Release();
	if(dxgiDevice)
		dxgiDevice->Release();
	if(!ok)
	{
		generator->Say(PSR_NV_LOG_INFO, "NVIDIA Video Frame Generation: this is not an NVIDIA graphics card");
		delete generator;
		return nullptr;
	}
	generator->cudaDevice = cuda;
	generator->width = width;
	generator->height = height;
	device->GetImmediateContext(&generator->context);
	D3D11_TEXTURE2D_DESC incoming{};
	incoming.Width = static_cast<UINT>(width);
	incoming.Height = static_cast<UINT>(height);
	incoming.MipLevels = incoming.ArraySize = 1;
	incoming.Format = tenBit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
	incoming.SampleDesc.Count = 1;
	incoming.Usage = D3D11_USAGE_DEFAULT;
	incoming.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
	if(FAILED(device->CreateTexture2D(&incoming, nullptr, &generator->incoming)))
	{
		generator->Say(PSR_NV_LOG_WARNING, "NVIDIA Video Frame Generation: no room for the pictures on their way to it");
		Destroy(generator);
		return nullptr;
	}

	int pixelFormat = 0, componentType = 0;
	unsigned char layout = 0;
	const unsigned w = static_cast<unsigned>(width), h = static_cast<unsigned>(height);
	const auto image = [&](NvImage &target) {
		return generator->Good(libraries.ImageAlloc(&target, w, h, pixelFormat, componentType, kChunky, kOnCard, 32), "making room for a picture");
	};
	ok = generator->Good(libraries.StreamCreate(&generator->stream), "starting CUDA")
			&& generator->Good(libraries.FromD3DFormat(tenBit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM, &pixelFormat, &componentType, &layout), "reading the pictures' format")
			&& image(generator->pictures[0]) && image(generator->pictures[1]) && image(generator->result)
			&& generator->Good(libraries.CreateEffect(kEffect, &generator->effect), "starting the effect")
			&& generator->Good(libraries.SetCudaStream(generator->effect, "CudaStream", generator->stream), "setting it up")
			&& generator->Good(libraries.SetU32(generator->effect, "InputWidth", w), "setting it up")
			&& generator->Good(libraries.SetU32(generator->effect, "InputHeight", h), "setting it up")
			&& generator->Good(libraries.SetU32(generator->effect, "Mode", static_cast<unsigned>(mode < 0 ? 0 : mode > 2 ? 2 : mode)), "setting it up")
			&& generator->Good(libraries.SetU32(generator->effect, "AutomaticShotChangeDetectionEnabled", 1), "setting it up")
			&& generator->Good(libraries.Load(generator->effect), "loading the network")
			&& generator->Good(libraries.SetImage(generator->effect, "DstImage0", &generator->result), "setting it up")
			// (0: every picture is asked for by its instant)
			&& generator->Good(libraries.SetU32(generator->effect, "FrameMultiplier", 0), "setting it up");
	// The first pictures of a network take longer than all the others: they are made here, from
	// nothing and for nobody, on the thread it is loaded on, rather than during the stream.
	for(int i = 0; ok && i < 2; i++)
	{
		ok = generator->Good(libraries.SetImage(generator->effect, "SrcImage0", &generator->pictures[0]), "a first try")
				&& generator->Good(libraries.SetImage(generator->effect, "SrcImage1", &generator->pictures[1]), "a first try")
				&& generator->Good(libraries.SetU32(generator->effect, "ShotChange", 0), "a first try")
				&& generator->Good(libraries.SetF32(generator->effect, "Timestep", 0.5f), "a first try")
				&& generator->Good(libraries.Run(generator->effect, 0), "a first try");
	}
	if(!ok)
	{
		Destroy(generator);
		return nullptr;
	}
	generator->Say(PSR_NV_LOG_INFO, std::format("NVIDIA Video Frame Generation {} ready: {}x{}, {} bits, {} quality", libraries.version, width, height, tenBit ? 10 : 8,
			mode <= 0 ? "low" : mode == 1 ? "medium" : "high"));
	return generator;
}

void Destroy(PsrNvFrameGen *generator)
{
	if(!generator)
		return;
	libraries.SetDevice(generator->cudaDevice);
	if(generator->stream)
		libraries.StreamSynchronize(generator->stream);
	for(PsrNvFrameGen::Known *entry : generator->known)
		generator->Forget(entry);
	generator->known.clear();
	if(generator->incoming)
		generator->incoming->Release();
	if(generator->context)
		generator->context->Release();
	if(generator->effect)
		libraries.DestroyEffect(generator->effect);
	for(NvImage *image : { &generator->pictures[0], &generator->pictures[1], &generator->result, &generator->scratch })
	{
		if(image->pixels)
			libraries.ImageDealloc(image);
	}
	if(generator->stream)
		libraries.StreamDestroy(generator->stream);
	delete generator;
}

int Pair(PsrNvFrameGen *generator, ID3D11Texture2D *previous, ID3D11Texture2D *current, int follows)
{
	if(!generator || generator->failed || !previous || !current)
		return 0;
	libraries.SetDevice(generator->cudaDevice); // (CUDA keeps it per thread)
	generator->pairSet = false;
	// The previous picture is the current one of the pair before: already on this side.
	if(!follows || !generator->haveNewest)
	{
		if(!generator->Take(previous, generator->pictures[generator->newest]))
			return 0;
	}
	const int before = generator->newest;
	generator->newest ^= 1;
	if(!generator->Take(current, generator->pictures[generator->newest]))
		return 0;
	generator->haveNewest = true;
	// (both have to be given anew for every pair, even when they are where they were)
	generator->pairSet = generator->Good(libraries.SetImage(generator->effect, "SrcImage0", &generator->pictures[before]), "giving the pictures")
			&& generator->Good(libraries.SetImage(generator->effect, "SrcImage1", &generator->pictures[generator->newest]), "giving the pictures")
			&& generator->Good(libraries.SetU32(generator->effect, "ShotChange", 0), "giving the pictures");
	return generator->pairSet ? 1 : 0;
}

int Picture(PsrNvFrameGen *generator, float t, ID3D11Texture2D *output)
{
	if(!generator || generator->failed || !generator->pairSet || !output || t <= 0.0f || t >= 1.0f)
		return 0;
	libraries.SetDevice(generator->cudaDevice);
	return generator->Good(libraries.SetF32(generator->effect, "Timestep", t), "asking for a picture") && generator->Good(libraries.Run(generator->effect, 1), "making a picture")
					&& generator->Copy(output, generator->result, true)
			? 1
			: 0;
}

} // namespace psr_framegen
