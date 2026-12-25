// NVIDIA Video Frame Generation for distalink_nvidia.dll (see FrameGen.cpp). MIT licence
// (nvidia/LICENSE.txt).
#pragma once

#include "psr_nvidia.h"

namespace psr_framegen {

PsrNvFrameGen *Create(ID3D11Device *device, const wchar_t *folder, int width, int height, int tenBit, int mode, PsrNvLogFn log, void *logUser);
void Destroy(PsrNvFrameGen *generator);
int Pair(PsrNvFrameGen *generator, ID3D11Texture2D *previous, ID3D11Texture2D *current, int follows);
int Picture(PsrNvFrameGen *generator, float t, ID3D11Texture2D *output);

} // namespace psr_framegen
