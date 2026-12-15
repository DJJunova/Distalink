#include "render/Reflex.h"

#include "render/RtxVideo.h"
#include "util/Log.h"

namespace psr {

namespace {

void ReflexLog(void *, int level, const char *message)
{
	if(!message)
		return;
	if(level == PSR_NV_LOG_WARNING)
		LogWarn("reflex", "{}", message);
	else if(level == PSR_NV_LOG_DEBUG)
		LogDebug("reflex", "{}", message);
	else
		LogInfo("reflex", "{}", message);
}

} // namespace

Reflex::~Reflex()
{
	Close();
}

bool Reflex::Open(ID3D11Device *device)
{
	if(device_)
		return true;
	if(!device)
		return false;
	api_ = NvidiaModule();
	if(!api_ || !api_->ReflexOpen || !api_->ReflexOpen(ReflexLog, nullptr))
		return false;
	// (the driver answers for this very device, or Reflex is not for it: a card too
	// old, a device that is not on the NVIDIA card)
	PsrNvReflexStatus status{};
	if(!api_->ReflexStatus(device, &status))
	{
		LogInfo("reflex", "NVIDIA Reflex is not available on this graphics card");
		return false;
	}
	device_ = device;
	return true;
}

void Reflex::Close()
{
	if(!device_)
		return;
	// (the driver's interface itself stays started until the program ends: see the module)
	api_->ReflexSetMode(device_, 0, 0);
	device_ = nullptr;
}

bool Reflex::SetMode(uint32_t flags, uint32_t minimumIntervalUs)
{
	return device_ && api_->ReflexSetMode(device_, flags, minimumIntervalUs) != 0;
}

void Reflex::Sleep()
{
	if(device_)
		api_->ReflexSleep(device_);
}

void Reflex::Marker(int marker, uint64_t frame)
{
	if(device_)
		api_->ReflexMarker(device_, marker, frame);
}

bool Reflex::ReadStatus(PsrNvReflexStatus &status)
{
	return device_ && api_->ReflexStatus(device_, &status) != 0;
}

int Reflex::ReadReports(PsrNvReflexReport *reports, int capacity)
{
	return device_ ? api_->ReflexReports(device_, reports, capacity) : 0;
}

} // namespace psr
