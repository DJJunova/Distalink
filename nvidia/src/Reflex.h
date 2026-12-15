// NVIDIA Reflex for distalink_nvidia.dll (see Reflex.cpp). MIT licence
// (nvidia/LICENSE.txt).
#pragma once

#include "psr_nvidia.h"

namespace psr_reflex {

int Open(PsrNvLogFn log, void *user);
int SetMode(IUnknown *device, uint32_t flags, uint32_t minimumIntervalUs);
int Sleep(IUnknown *device);
int Marker(IUnknown *device, int marker, uint64_t frame);
int Status(IUnknown *device, PsrNvReflexStatus *status);
int Reports(IUnknown *device, PsrNvReflexReport *reports, int capacity);

} // namespace psr_reflex
