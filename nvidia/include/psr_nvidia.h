/*
 * psr_nvidia.h -- interface between Distalink and its optional NVIDIA module.
 *
 * Distalink itself (GNU AGPL v3) contains no NVIDIA code. Everything it does with
 * NVIDIA's RTX technologies -- DLSS, DLSS 5, RTX Video Super Resolution driven
 * directly, RTX Video HDR -- lives in a separate library, distalink_nvidia.dll, which Distalink
 * loads at run time from the "nvidia" folder next to its executable, when that
 * folder is there.
 *
 * This header and the module's own source files are distributed under the MIT
 * licence (nvidia/LICENSE.txt). The NVIDIA components compiled into the module
 * or shipped with it are under NVIDIA's own licence, which is not an open-source
 * licence.
 *
 * Every call happens on Distalink's render thread, FrameGenCreate and NeuralCreate excepted. Those that
 * work with NGX (all but the Reflex* and FrameGen* ones) are made with its Direct3D
 * device lock held; see the notes on the others.
 */
#pragma once

#include <d3d11.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Changes whenever the table below changes: Distalink refuses a module made for
   another version of it. */
#define PSR_NVIDIA_API_VERSION 5u /* 2: PsrNvDlssFrame says what its motion is multiplied by; 3: NVIDIA Reflex; 4: Video Frame Generation; 5: DLSS 5 */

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

/* NVIDIA Reflex: what is asked of the driver (bit flags of ReflexSetMode). */
enum
{
	PSR_NV_REFLEX_LOW_LATENCY = 1u, /* low latency mode */
	PSR_NV_REFLEX_BOOST = 2u        /* the card kept at its highest clock, whatever the work */
};

/* The moments of a picture's making the driver is told of (ReflexMarker). The
   numbers are NVAPI's own. */
enum
{
	PSR_NV_REFLEX_SIMULATION_START = 0,
	PSR_NV_REFLEX_SIMULATION_END = 1,
	PSR_NV_REFLEX_RENDERSUBMIT_START = 2,
	PSR_NV_REFLEX_RENDERSUBMIT_END = 3,
	PSR_NV_REFLEX_PRESENT_START = 4,
	PSR_NV_REFLEX_PRESENT_END = 5
};

/* What the driver says of Reflex right now. */
typedef struct PsrNvReflexStatus
{
	uint8_t lowLatency;        /* low latency mode is on in the driver (the NVIDIA app can override the request) */
	uint8_t usesSleep;         /* the driver sees ReflexSleep called once per picture */
	uint8_t fullscreenVrr;     /* a variable refresh rate is in use, full screen */
	uint8_t controlPanelVsync; /* the NVIDIA app forces V-Sync on */
	uint32_t sleepIntervalUs;  /* how long the driver last made the program wait */
} PsrNvReflexStatus;

/* One picture as the driver saw it go by: times in microseconds, by the driver's
   own clock (0: not told). */
typedef struct PsrNvReflexReport
{
	uint64_t frame;
	uint64_t simStartUs;
	uint64_t renderSubmitStartUs;
	uint64_t renderSubmitEndUs;
	uint64_t presentStartUs;
	uint64_t presentEndUs;
	uint64_t driverStartUs;
	uint64_t driverEndUs;
	uint64_t osQueueStartUs;
	uint64_t osQueueEndUs;
	uint64_t gpuStartUs;
	uint64_t gpuEndUs;
	uint32_t gpuActiveUs; /* the card's own work between those two, its idle moments left out */
	uint32_t gpuFrameUs;  /* from the end of the picture before to the end of this one */
} PsrNvReflexReport;

/* Video Frame Generation: how much work goes into each picture (FrameGenCreate). */
enum
{
	PSR_NV_FRAMEGEN_LOW = 0,
	PSR_NV_FRAMEGEN_MEDIUM = 1,
	PSR_NV_FRAMEGEN_HIGH = 2
};
typedef struct PsrNvFrameGen PsrNvFrameGen;

/* One picture handed to DLSS 5 (NeuralRender). */
typedef struct PsrNvNeuralFrame
{
	ID3D11Texture2D *color;  /* SDR RGB picture as a display shows it (8 or 10 bits per colour) */
	ID3D11Texture2D *motion; /* RG16F, pixels, current -> previous */
	ID3D11Texture2D *output; /* same format as `color` */
	int32_t width;           /* of all three: the network works at the picture's own size */
	int32_t height;
	float intensity; /* 0 (the picture as it was) to 1 (NVIDIA's own setting) */
	int32_t style;   /* 0 (NVIDIA's own choice) to 2 */
	uint8_t reset;   /* forget the previous pictures (first one, change of scene) */
} PsrNvNeuralFrame;
typedef struct PsrNvNeural PsrNvNeural;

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

	/* NVIDIA Reflex: the driver's low-latency interface (NVAPI). It has nothing to
	   do with NGX: these work without Create, on the Direct3D device they are given.
	   ReflexOpen: non-zero when the driver offers it; it has no counterpart, the
	   driver's interface stays started until the program ends (stopping it while the
	   device exists makes the program die when the device goes). ReflexSetMode:
	   PSR_NV_REFLEX_* flags, 0 to switch everything off; minimumIntervalUs: the least
	   time the driver leaves between two pictures, 0 for none (what Distalink asks:
	   the stream sets the pace); both hold for the device until changed. ReflexSleep:
	   once per picture, before the picture begins, WITHOUT the device lock (the
	   driver may hold the caller back there). ReflexMarker: one of
	   PSR_NV_REFLEX_*_START / _END with the picture's number, which only ever goes up.
	   ReflexReports: the pictures the driver has finished with, oldest first, at most
	   64; returns how many. The others return non-zero on success. */
	int (*ReflexOpen)(PsrNvLogFn log, void *logUser);
	int (*ReflexSetMode)(IUnknown *device, uint32_t flags, uint32_t minimumIntervalUs);
	int (*ReflexSleep)(IUnknown *device);
	int (*ReflexMarker)(IUnknown *device, int marker, uint64_t frame);
	int (*ReflexStatus)(IUnknown *device, PsrNvReflexStatus *status);
	int (*ReflexReports)(IUnknown *device, PsrNvReflexReport *reports, int capacity);

	/* Video Frame Generation, of NVIDIA's Video Effects SDK: pictures between two
	   pictures of a video, made by a neural network from the two alone (GeForce RTX 40
	   series and later). Nothing of it is in this module or shipped with it: `folder`
	   holds the libraries it runs on, which Distalink fetches from NVIDIA when the user
	   asks for them. It has nothing to do with NGX: these work without Create.
	   FrameGenCreate: a network for pictures of that size and precision (8 or 10 bits
	   per colour); mode: PSR_NV_FRAMEGEN_*. It takes from a third of a second to a second
	   or two and may be called on a thread of its own, without the device lock; NULL when
	   it cannot run (another card, libraries that are missing).
	   The others, on the render thread, with the device lock held. FrameGenPair: the two
	   pictures the next ones go between; follows: `previous` is what `current` was in the
	   call before. FrameGenPicture: the picture at instant t (0 < t < 1) into a texture of
	   the same size and format. They return non-zero on success; the card does the work in
	   order with the drawing around it. */
	PsrNvFrameGen *(*FrameGenCreate)(ID3D11Device *device, const wchar_t *folder, int width, int height, int tenBit, int mode, PsrNvLogFn log, void *logUser);
	void (*FrameGenDestroy)(PsrNvFrameGen *generator);
	int (*FrameGenPair)(PsrNvFrameGen *generator, ID3D11Texture2D *previous, ID3D11Texture2D *current, int follows);
	int (*FrameGenPicture)(PsrNvFrameGen *generator, float t, ID3D11Texture2D *output);

	/* DLSS 5 (3D-Guided Neural Rendering): the light, the shadows and the materials of a
	   picture drawn again by a neural network, at the picture's own size. Nothing of it is in
	   this module or shipped with it: `folder` holds nvngx_dlssnr.dll, which the user has from
	   a game of theirs and gave to Distalink. It runs on a Direct3D 12 device of its own and
	   works without Create, but NGX runs it too. NeuralCreate: starts NGX for that device and
	   asks it whether the network may run here; NULL when it may not (another card, a driver
	   that is too old, not the right library). width, height: of the pictures to come, for the
	   network to be ready for the first one (0: not known). It takes two or three seconds and may be called
	   on a thread of its own, without the device lock; whatever else of this table works with
	   NGX waits until it is done. The others, on the render thread, with the device lock held.
	   NeuralRender creates the network (again, when the size changed) and runs it;
	   non-zero on success, the card doing the work in order with the drawing around it. */
	PsrNvNeural *(*NeuralCreate)(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *folder, const wchar_t *dataDir, const char *appVersion, int width,
			int height, PsrNvLogFn log, void *logUser);
	void (*NeuralDestroy)(PsrNvNeural *neural);
	int (*NeuralRender)(PsrNvNeural *neural, const PsrNvNeuralFrame *frame);
} PsrNvidiaApi;

/* NULL when the module does not provide this version of the table. */
typedef const PsrNvidiaApi *(*PsrNvidiaGetApiFn)(uint32_t version);

#ifdef __cplusplus
}
#endif
