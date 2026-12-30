#include "render/NeuralRender.h"

#include "psr_nvidia.h"
#include "render/RtxVideo.h"
#include "util/Log.h"

#include <algorithm>
#include <utility>

namespace psr {

namespace {

void NeuralLog(void *, int level, const char *message)
{
	if(!message)
		return;
	if(level == PSR_NV_LOG_WARNING)
		LogWarn("dlss5", "{}", message);
	else if(level == PSR_NV_LOG_DEBUG)
		LogDebug("dlss5", "{}", message);
	else
		LogInfo("dlss5", "{}", message);
}

} // namespace

NeuralRender::~NeuralRender()
{
	Finish();
	Stop();
}

void NeuralRender::Wait()
{
	if(loader_.joinable())
		loader_.join();
}

void NeuralRender::Collect()
{
	if(!pending_ || loading_)
		return;
	Wait(); // (it is at its end)
	pending_ = false;
	PsrNvNeural *fresh = loaded_.exchange(nullptr);
	if(!wanted_)
	{
		Drop(fresh);
		return;
	}
	neural_ = fresh;
	folder_ = loadingFor_;
	failed_ = !fresh;
}

void NeuralRender::Drop(PsrNvNeural *neural)
{
	if(!neural)
		return;
	// (its library stays loaded: each time it is unloaded, some of what it had allocated is lost)
	const ULONGLONG begun = GetTickCount64();
	KeepNetworksLoaded();
	api_->NeuralDestroy(neural);
	LogInfo("dlss5", "DLSS 5 released in {} ms", GetTickCount64() - begun);
}

NeuralRender::State NeuralRender::Where(const std::wstring &folder)
{
	Collect();
	if(!Settled(folder))
		return State::Loading;
	return neural_ ? State::Ready : State::Failed;
}

void NeuralRender::Start(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &folder, const std::wstring &dataDir, int width, int height, HANDLE done)
{
	Collect();
	if(Settled(folder))
		return;
	if(pending_)
	{
		// (one at a time: another library than the one on its way waits for the next call)
		wanted_ = loadingFor_ == folder;
		return;
	}
	Drop(std::exchange(neural_, nullptr));
	folder_ = folder;
	failed_ = false;
	api_ = NvidiaModule();
	if(!api_ || !api_->NeuralCreate || folder.empty())
	{
		failed_ = true;
		return;
	}
	loadingFor_ = folder;
	loading_ = pending_ = wanted_ = true;
	device->AddRef();
	context->AddRef();
	loader_ = std::thread([this, device, context, folder, dataDir, width, height, done] {
		SetThreadDescription(GetCurrentThread(), L"Distalink DLSS 5 loader");
		const ULONGLONG begun = GetTickCount64();
		PsrNvNeural *fresh = api_->NeuralCreate(device, context, folder.c_str(), dataDir.c_str(), PSR_VERSION, width, height, NeuralLog, nullptr);
		context->Release();
		device->Release();
		if(fresh)
			LogInfo("dlss5", "DLSS 5 started in {} ms", GetTickCount64() - begun);
		loaded_ = fresh;
		loading_ = false;
		if(done)
			SetEvent(done);
	});
}

bool NeuralRender::Render(const Frame &frame)
{
	if(!neural_)
		return false;
	PsrNvNeuralFrame nv{};
	nv.color = frame.color;
	nv.motion = frame.motion;
	nv.output = frame.output;
	nv.width = frame.width;
	nv.height = frame.height;
	nv.intensity = std::clamp(frame.intensity, 0.0f, 1.0f);
	nv.style = frame.style;
	nv.reset = frame.reset ? 1 : 0;
	return api_->NeuralRender(neural_, &nv) != 0;
}

void NeuralRender::Stop()
{
	wanted_ = false;
	Collect();
	Drop(std::exchange(neural_, nullptr));
	folder_.clear();
	failed_ = false;
}

void NeuralRender::Finish()
{
	Wait();
	Drop(loaded_.exchange(nullptr));
	pending_ = false;
}

} // namespace psr
