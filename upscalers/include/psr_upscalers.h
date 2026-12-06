/*
 * psr_upscalers.h -- interface between Distalink and its optional module of
 * upscalers that only exist for Direct3D 12: AMD FSR and Intel XeSS.
 *
 * Distalink draws with Direct3D 11. Those two technologies have no Direct3D 11
 * form that runs on every graphics card (FSR has none at all, XeSS only on Intel
 * Arc cards), so they live in a separate library, distalink_upscalers.dll, which
 * Distalink loads at run time from the "upscalers" folder next to its executable,
 * when that folder is there. The library opens a Direct3D 12 device of its own on
 * the same graphics card and exchanges pictures with Distalink through textures
 * both devices see.
 *
 * This header and the module's own source files are distributed under the MIT
 * licence (upscalers/LICENSE.txt). The AMD and Intel components shipped next to
 * the module are under their own licences.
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
#define PSR_UPSCALERS_API_VERSION 1u

/* The one function distalink_upscalers.dll exports (type: PsrUpscalersGetApiFn). */
#define PSR_UPSCALERS_ENTRY_POINT "PsrUpscalersGetApi"

/* Levels of the messages the module hands to PsrUpLogFn. */
enum
{
	PSR_UP_LOG_DEBUG = 0,
	PSR_UP_LOG_INFO = 1,
	PSR_UP_LOG_WARNING = 2
};
typedef void (*PsrUpLogFn)(void *user, int level, const char *message);

/* The technologies (bit flags of Features(), and PsrUpFrame::technology). */
enum
{
	PSR_UP_FSR = 1u,  /* AMD FSR: the version the graphics card and its driver offer */
	PSR_UP_XESS = 2u, /* Intel XeSS Super Resolution */
	PSR_UP_COPY = 128u /* (test) the picture as it is, through the same path; same size only */
};

/* One picture handed to an upscaler. */
typedef struct PsrUpFrame
{
	uint32_t technology;     /* one of PSR_UP_* */
	ID3D11Texture2D *color;  /* SDR RGB picture (8 or 10 bits per colour), inWidth x inHeight */
	ID3D11Texture2D *motion; /* RG16F, inWidth x inHeight: pixels of the input, current -> previous */
	ID3D11Texture2D *output; /* outWidth x outHeight, same format as `color` */
	int32_t inWidth;
	int32_t inHeight;
	int32_t outWidth;
	int32_t outHeight;
	uint8_t reset;  /* forget the previous pictures (first one, change of scene) */
	float frameMs;  /* time since the previous picture, 0 when unknown */
	/* FSR: 0 lets the driver choose (FSR 4 on the Radeon cards that have it, FSR 3.1
	   elsewhere); 3 keeps to FSR 3.1. Other technologies: unused. */
	int32_t generation;
	float sharpness; /* 0..1, the technology's own sharpening (0: none) */
	/* What a vector of `motion` is multiplied by to give pixels of the input (the
	   motion was estimated on a smaller picture); 0: 1. */
	float motionScaleX;
	float motionScaleY;
} PsrUpFrame;

typedef struct PsrUpContext PsrUpContext;

typedef struct PsrUpscalersApi
{
	uint32_t size;    /* sizeof(PsrUpscalersApi) as the module was built */
	uint32_t version; /* PSR_UPSCALERS_API_VERSION */
	/* What the module was built with, for the log. */
	const char *description;

	/* Opens the Direct3D 12 device beside this Direct3D 11 one and looks for the
	   technologies' libraries next to the module. NULL when the two devices cannot
	   share pictures (Windows before 10 version 1703, no Direct3D 12). */
	PsrUpContext *(*Create)(ID3D11Device *device, ID3D11DeviceContext *context, PsrUpLogFn log, void *logUser);
	void (*Destroy)(PsrUpContext *context);
	/* PSR_UP_* that can be asked for on this graphics card. */
	uint32_t (*Features)(PsrUpContext *context);
	/* What a technology is, for the interface and the log ("FSR 3.1.6",
	   "FSR 4.1.2", "XeSS 3.0.2"); "" when it is not there. For FSR it is only known
	   for sure once a picture has gone through. */
	const char *(*Name)(PsrUpContext *context, uint32_t technology);
	/* Creates (or re-creates, when a size or the technology changed) the upscaler
	   and runs it. Zero: it cannot be used with these sizes or on this card; the
	   caller falls back on another method. */
	int (*Upscale)(PsrUpContext *context, const PsrUpFrame *frame);
	/* Frees the upscaler in use, once the card has finished with it (FSR's context,
	   XeSS's set-up). The pictures shared between the two devices and the devices
	   themselves stay until Destroy. */
	void (*Release)(PsrUpContext *context);
} PsrUpscalersApi;

/* NULL when the module does not provide this version of the table. */
typedef const PsrUpscalersApi *(*PsrUpscalersGetApiFn)(uint32_t version);

#ifdef __cplusplus
}
#endif
