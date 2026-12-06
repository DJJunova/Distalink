/*
 * psr_nvidia.h -- interface between Distalink and its optional NVIDIA module.
 *
 * Distalink itself (GNU AGPL v3) contains no NVIDIA code. Everything it does with
 * NVIDIA's RTX SDKs -- DLSS, RTX Video Super Resolution driven directly, RTX
 * Video HDR -- lives in a separate library, distalink_nvidia.dll, which Distalink
 * loads at run time from the "nvidia" folder next to its executable, when that
 * folder is there.
 *
 * This header and the module's own source files are distributed under the MIT
 * licence (nvidia/LICENSE.txt). The NVIDIA components compiled into the module
 * or shipped with it are under NVIDIA's own licence, which is not an open-source
 * licence.
 *
 * Every call happens on Distalink's render thread, with its Direct3D device lock
 * held.
 */
#pragma once

#include <d3d11.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Changes whenever the table below changes: Distalink refuses a module made for
   another version of it. */
#define PSR_NVIDIA_API_VERSION 2u /* 2: PsrNvDlssFrame says what its motion is multiplied by */

/* The one function distalink_nvidia.dll exports (type: PsrNvidiaGetApiFn). */
#define PSR_NVIDIA_ENTRY_POINT "PsrNvidiaGetApi"

/* Levels of the messages the module hands to PsrNvLogFn. */
enum
{
	PSR_NV_LOG_DEBUG = 0,
	PSR_NV_LOG_INFO = 1,
	PSR_NV_LOG_WARNING = 2
};
typedef void (*PsrNvLogFn)(void *user, int level, const char *message);

/* What the graphics card and its driver offer (bit flags of Features()). */
enum
{
	PSR_NV_FEATURE_VSR = 1u,  /* RTX Video Super Resolution */
	PSR_NV_FEATURE_HDR = 2u,  /* RTX Video HDR */
	PSR_NV_FEATURE_DLSS = 4u  /* DLSS Super Resolution */
};

typedef struct PsrNvRect
{
	int32_t left;
	int32_t top;
	int32_t right;
	int32_t bottom;
} PsrNvRect;

/* One picture handed to DLSS. */
typedef struct PsrNvDlssFrame
{
	ID3D11Texture2D *color;  /* SDR RGB picture (8 or 10 bits per colour), inWidth x inHeight */
	ID3D11Texture2D *motion; /* RG16F, pixels of the input, current -> previous */
	ID3D11Texture2D *depth;  /* one channel, same size as the input */
	ID3D11Texture2D *output; /* outWidth x outHeight, created with unordered access */
	int32_t inWidth;
	int32_t inHeight;
	int32_t outWidth;
	int32_t outHeight;
	char model;     /* 'K' (DLSS 4), 'L' or 'M' (DLSS 4.5); 0: NVIDIA's choice for the enlargement */
	uint8_t reset;  /* forget the previous pictures (first one, change of scene) */
	float frameMs;  /* time since the previous picture, 0 when unknown */
	/* What a vector of `motion` is multiplied by to give pixels of the input (the
	   motion was estimated on a smaller picture); 0: 1. */
	float motionScaleX;
	float motionScaleY;
} PsrNvDlssFrame;

typedef struct PsrNvContext PsrNvContext;

typedef struct PsrNvidiaApi
{
	uint32_t size;    /* sizeof(PsrNvidiaApi) as the module was built */
	uint32_t version; /* PSR_NVIDIA_API_VERSION */
	/* What the module was built with, for the log. */
	const char *description;

	/* Starts NVIDIA NGX on this device. dataDir: a writable folder for NGX's own
	   files. appVersion: Distalink's version. NULL when NGX could not start (no
	   NVIDIA card, driver too old...). */
	PsrNvContext *(*Create)(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *dataDir, const char *appVersion,
			PsrNvLogFn log, void *logUser);
	/* Frees every network and stops NGX. */
	void (*Destroy)(PsrNvContext *context);
	/* PSR_NV_FEATURE_* the card and driver offer. */
	uint32_t (*Features)(PsrNvContext *context);

	/* RTX Video Super Resolution. PrepareVsr loads the network ahead of the first
	   picture. Upscale: input is an SDR picture (8 or 10 bits per colour), output a
	   texture of the same precision created with unordered access; quality: 1
	   (light) to 4 (ultra). Non-zero on success. */
	int (*PrepareVsr)(PsrNvContext *context);
	void (*ReleaseVsr)(PsrNvContext *context);
	int (*Upscale)(PsrNvContext *context, ID3D11Texture2D *input, const PsrNvRect *inputRect, ID3D11Texture2D *output,
			const PsrNvRect *outputRect, int quality);

	/* RTX Video HDR: an SDR picture (8 or 10 bits) turned into HDR10 values (PQ,
	   BT.2020) in a 10-bit texture of the same size created with unordered access.
	   contrast, saturation: 0..200 (100 = neutral); middleGray: 10..100;
	   peakNits: 400..2000. Non-zero on success. */
	int (*ToHdr)(PsrNvContext *context, ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast,
			int saturation, int middleGray, int peakNits);
	void (*ReleaseHdr)(PsrNvContext *context);

	/* DLSS Super Resolution. Creates (or re-creates, when a size or the model
	   changed) the network and runs it. Zero: DLSS cannot be used with these
	   sizes; the caller falls back on another method. */
	int (*Dlss)(PsrNvContext *context, const PsrNvDlssFrame *frame);
	/* The model the current network was created with: 'K', 'L' or 'M'; 0 when none. */
	char (*DlssModel)(PsrNvContext *context);
	void (*ReleaseDlss)(PsrNvContext *context);
} PsrNvidiaApi;

/* NULL when the module does not provide this version of the table. */
typedef const PsrNvidiaApi *(*PsrNvidiaGetApiFn)(uint32_t version);

#ifdef __cplusplus
}
#endif
