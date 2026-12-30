// DLSS 5 (3D-Guided Neural Rendering) for distalink_nvidia.dll (see NeuralRendering.cpp).
// MIT licence (nvidia/LICENSE.txt).
#pragma once

#include "psr_nvidia.h"

#include <mutex>

/// NVIDIA NGX is not made to be used by two threads at once, whatever the devices they use it
/// for: held around every call of it (by NvidiaModule.cpp too).
std::recursive_mutex &NgxTurn();

namespace psr_neural {

PsrNvNeural *Create(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *folder, const wchar_t *dataDir, const char *appVersion, int width,
		int height, PsrNvLogFn log, void *logUser);
void Destroy(PsrNvNeural *neural);
int Render(PsrNvNeural *neural, const PsrNvNeuralFrame *frame);

} // namespace psr_neural
