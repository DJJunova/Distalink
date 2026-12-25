/*
 * Distalink core -- C ABI between Distalink.exe (MSVC, C++) and distalink_core.dll.
 *
 * The DLL contains the Remote Play protocol implementation from chiaki-ng
 * (AGPL-3.0-only, with OpenSSL exception) and is built with GCC, exactly like
 * the official chiaki-ng Windows release. Nothing from chiaki's own headers
 * crosses this boundary: only the plain types declared here, so both sides can
 * be built with different compilers.
 *
 * Threading: every callback is invoked on a thread owned by the core
 * (network, session or discovery thread). Callbacks must return quickly and
 * must not call psr_*_free / psr_session_destroy for the object that is
 * calling them.
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef PSR_CORE_H
#define PSR_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(PSR_CORE_BUILD)
#define PSR_API __declspec(dllexport)
#else
#define PSR_API __declspec(dllimport)
#endif
#define PSR_CALL __cdecl

#define PSR_CORE_ABI_VERSION 2

/* ------------------------------------------------------------------ library */

/* Same bit values as chiaki's log levels. */
enum {
	PSR_LOG_ERROR = 1 << 0,
	PSR_LOG_WARNING = 1 << 1,
	PSR_LOG_INFO = 1 << 2,
	PSR_LOG_VERBOSE = 1 << 3,
	PSR_LOG_DEBUG = 1 << 4,
	PSR_LOG_ALL = (1 << 5) - 1
};

typedef void (PSR_CALL *psr_log_cb)(int level, const char *msg, void *user);

PSR_API int PSR_CALL psr_core_abi_version(void);

/* Must be called once before anything else. Returns 0 on success. */
PSR_API int PSR_CALL psr_core_init(psr_log_cb cb, void *user, uint32_t level_mask);
PSR_API void PSR_CALL psr_core_set_log_mask(uint32_t level_mask);

/* e.g. "chiaki-ng 1.10.1" */
PSR_API const char *PSR_CALL psr_core_protocol_version(void);

/* Human readable text for an error code returned by any psr_* function. */
PSR_API const char *PSR_CALL psr_error_string(int code);

/* Errors of psr_session_psn_connect: which step of the connection through PSN
 * failed. Outside chiaki's own codes (0..21), which keep coming back as they
 * are for everything else, a cancellation included (psr_session_psn_cancel). */
enum {
	PSR_ERR_PSN_UPNP = 1001,    /* the router could not be asked for a port (UPnP) */
	PSR_ERR_PSN_SESSION = 1002, /* no PSN session: PSN refused it or could not be reached */
	PSR_ERR_PSN_LOCAL = 1003,   /* this PC could not prepare its side of the connection */
	PSR_ERR_PSN_CONSOLE = 1004  /* the console did not answer through PSN */
};

/* Console generations / firmware families (values are chiaki's). */
enum {
	PSR_TARGET_PS4_UNKNOWN = 0,
	PSR_TARGET_PS4_8 = 800,
	PSR_TARGET_PS4_9 = 900,
	PSR_TARGET_PS4_10 = 1000,
	PSR_TARGET_PS5_UNKNOWN = 1000000,
	PSR_TARGET_PS5_1 = 1000100
};

/* ---------------------------------------------------------------- discovery */

enum { PSR_HOST_STATE_UNKNOWN = 0, PSR_HOST_STATE_READY = 1, PSR_HOST_STATE_STANDBY = 2 };

typedef struct psr_host_info {
	int32_t state;
	int32_t is_ps5;
	int32_t target;
	uint16_t request_port;
	uint16_t reserved;
	char addr[64];
	char name[64];
	char type[16];
	char id[32]; /* MAC address, 12 hex digits */
	char system_version[16];
	char protocol_version[16];
	char running_app_titleid[16];
	char running_app_name[128];
} psr_host_info;

/* Called with the complete current list each time it changes. */
typedef void (PSR_CALL *psr_discovery_cb)(const psr_host_info *hosts, size_t count, void *user);

typedef struct psr_discovery psr_discovery;

/* Broadcast discovery on every Ethernet / Wi-Fi interface (IPv4). */
PSR_API psr_discovery *PSR_CALL psr_discovery_start_lan(uint32_t ping_ms, psr_discovery_cb cb, void *user);

/* Unicast discovery of one known host (IPv4/IPv6 literal or hostname). */
PSR_API psr_discovery *PSR_CALL psr_discovery_start_host(const char *host, uint32_t ping_ms, psr_discovery_cb cb, void *user);

PSR_API void PSR_CALL psr_discovery_stop(psr_discovery *discovery);

/* Sends one wake-up packet. regist_key is the text key obtained at pairing. */
PSR_API int PSR_CALL psr_wakeup(const char *host, const char *regist_key, int ps5);

/* The same packet, sent from the socket of a running discovery (the one of
 * psr_discovery_start_host for that console). psr_wakeup opens a throwaway
 * socket, which first has to find a free port past the discovery sockets
 * already open (and the library logs each port it skips). Call it from the
 * thread that started and will stop that discovery. */
PSR_API int PSR_CALL psr_discovery_wakeup(psr_discovery *discovery, const char *host, const char *regist_key, int ps5);

/* ------------------------------------------------------------- registration */

typedef struct psr_regist_request {
	int32_t target;
	const char *host;
	int32_t broadcast;
	const char *psn_online_id; /* only for PS4 firmware < 7.0, otherwise NULL */
	uint8_t psn_account_id[8];
	uint32_t pin;
	uint32_t console_pin;
} psr_regist_request;

typedef struct psr_registered_host {
	int32_t target;
	char ap_ssid[0x30];
	char ap_bssid[0x20];
	char ap_key[0x50];
	char ap_name[0x20];
	uint8_t server_mac[6];
	uint8_t reserved[2];
	char server_nickname[0x20];
	char rp_regist_key[16]; /* zero padded text */
	uint32_t rp_key_type;
	uint8_t rp_key[16];
	uint32_t console_pin;
} psr_registered_host;

enum { PSR_REGIST_SUCCESS = 0, PSR_REGIST_FAILED = 1, PSR_REGIST_CANCELED = 2 };

typedef void (PSR_CALL *psr_regist_cb)(int result, const psr_registered_host *host, void *user);

typedef struct psr_regist psr_regist;

PSR_API psr_regist *PSR_CALL psr_regist_start(const psr_regist_request *request, psr_regist_cb cb, void *user);

/* Cancels if still running, waits for the worker and releases everything. */
PSR_API void PSR_CALL psr_regist_free(psr_regist *regist);

/* ------------------------------------------------------------------ session */

enum { PSR_CODEC_H264 = 0, PSR_CODEC_H265 = 1, PSR_CODEC_H265_HDR = 2 };

enum {
	PSR_BUTTON_CROSS = 1 << 0,
	PSR_BUTTON_MOON = 1 << 1,
	PSR_BUTTON_BOX = 1 << 2,
	PSR_BUTTON_PYRAMID = 1 << 3,
	PSR_BUTTON_DPAD_LEFT = 1 << 4,
	PSR_BUTTON_DPAD_RIGHT = 1 << 5,
	PSR_BUTTON_DPAD_UP = 1 << 6,
	PSR_BUTTON_DPAD_DOWN = 1 << 7,
	PSR_BUTTON_L1 = 1 << 8,
	PSR_BUTTON_R1 = 1 << 9,
	PSR_BUTTON_L3 = 1 << 10,
	PSR_BUTTON_R3 = 1 << 11,
	PSR_BUTTON_OPTIONS = 1 << 12,
	PSR_BUTTON_SHARE = 1 << 13,
	PSR_BUTTON_TOUCHPAD = 1 << 14,
	PSR_BUTTON_PS = 1 << 15
};

typedef struct psr_touch {
	uint16_t x, y;
	int8_t id; /* -1 = finger up */
	uint8_t reserved;
} psr_touch;

typedef struct psr_controller_state {
	uint32_t buttons;
	uint8_t l2, r2;
	int16_t left_x, left_y, right_x, right_y;
	uint8_t touch_id_next;
	uint8_t reserved;
	psr_touch touches[2];
	float gyro_x, gyro_y, gyro_z;
	float accel_x, accel_y, accel_z;
	float orient_x, orient_y, orient_z, orient_w;
} psr_controller_state;

/* Fills a state with the neutral values the console expects. */
PSR_API void PSR_CALL psr_controller_state_idle(psr_controller_state *state);

typedef struct psr_session_config {
	int32_t target;
	const char *host;
	char regist_key[16];
	uint8_t morning[16];

	uint32_t width, height, max_fps, bitrate_kbps;
	int32_t codec;

	int32_t enable_dualsense;
	int32_t enable_idr_on_fec_failure;
	int32_t disable_audio; /* stream without audio */
	int32_t disable_video; /* stream without video */
	/* Text entry from this side: the console sends PSR_EVENT_KEYBOARD_* instead
	 * of showing its own on-screen keyboard. */
	int32_t enable_keyboard;
	double packet_loss_max;

	/* Internet play through PSN. psn_token == NULL selects a direct connection. */
	const char *psn_token;
	uint8_t psn_account_id[8];
	int32_t auto_regist;
	int32_t port_guessing;
	int32_t port_guess_count;
	int32_t port_guess_sockets;

	/* PS5: what the console is asked for apart from the codec. 0 follows the codec;
	 * dynamic_range PSR_RANGE_SDR / PSR_RANGE_HDR asks for that range whatever the
	 * codec; a nonzero streaming_type is sent in place of the codec's own
	 * (1 H.264, 2 HEVC, 3 HEVC HDR). */
	int32_t dynamic_range;
	int32_t streaming_type;
} psr_session_config;

enum { PSR_RANGE_FROM_CODEC = 0, PSR_RANGE_SDR = 1, PSR_RANGE_HDR = 2 };

enum {
	PSR_EVENT_CONNECTED = 0,
	PSR_EVENT_QUIT,              /* i0 = reason, i1 = is_error, text = optional detail */
	PSR_EVENT_LOGIN_PIN_REQUEST, /* i0 = previous pin was incorrect */
	PSR_EVENT_HOLEPUNCH,         /* i0 = finished */
	PSR_EVENT_REGIST,            /* registered = host registered through PSN */
	PSR_EVENT_NICKNAME,          /* text = console nickname */
	PSR_EVENT_KEYBOARD_OPEN,     /* text = what the field already holds (may be NULL) */
	PSR_EVENT_KEYBOARD_TEXT,     /* text = current text */
	PSR_EVENT_KEYBOARD_CLOSE,
	PSR_EVENT_RUMBLE,            /* rumble_left / rumble_right */
	PSR_EVENT_TRIGGER_EFFECTS,   /* trigger_* */
	PSR_EVENT_MOTION_RESET,
	PSR_EVENT_LED_COLOR,         /* led */
	PSR_EVENT_PLAYER_INDEX,      /* i0 = index */
	PSR_EVENT_HAPTIC_INTENSITY,  /* i0 = PSR_INTENSITY_* */
	PSR_EVENT_TRIGGER_INTENSITY, /* i0 = PSR_INTENSITY_* */
	PSR_EVENT_VIDEO_FEC_FAILURE, /* i0 = frame index, i1 = idr request already sent */
	PSR_EVENT_CANT_DISPLAY       /* i0 = console cannot show this screen remotely */
};

enum { PSR_INTENSITY_OFF = 0, PSR_INTENSITY_STRONG = 1, PSR_INTENSITY_MEDIUM = 2, PSR_INTENSITY_WEAK = 3 };

/* Reasons carried by PSR_EVENT_QUIT (values are chiaki's ChiakiQuitReason). */
enum {
	PSR_QUIT_NONE = 0,
	PSR_QUIT_STOPPED,
	PSR_QUIT_SESSION_REQUEST_UNKNOWN,
	PSR_QUIT_SESSION_REQUEST_CONNECTION_REFUSED,
	PSR_QUIT_SESSION_REQUEST_RP_IN_USE,
	PSR_QUIT_SESSION_REQUEST_RP_CRASH,
	PSR_QUIT_SESSION_REQUEST_RP_VERSION_MISMATCH,
	PSR_QUIT_CTRL_UNKNOWN,
	PSR_QUIT_CTRL_CONNECT_FAILED,
	PSR_QUIT_CTRL_CONNECTION_REFUSED,
	PSR_QUIT_STREAM_CONNECTION_UNKNOWN,
	PSR_QUIT_STREAM_CONNECTION_REMOTE_DISCONNECTED,
	PSR_QUIT_STREAM_CONNECTION_REMOTE_SHUTDOWN,
	PSR_QUIT_PSN_REGIST_FAILED
};

typedef struct psr_event {
	int32_t type;
	int32_t i0;
	int32_t i1;
	const char *text; /* valid only during the callback */
	uint8_t rumble_left, rumble_right;
	uint8_t led[3];
	uint8_t trigger_type_left, trigger_type_right;
	uint8_t trigger_left[10];
	uint8_t trigger_right[10];
	const psr_registered_host *registered; /* valid only during the callback */
} psr_event;

typedef struct psr_session_callbacks {
	/* One complete access unit (Annex B). The buffer has at least 64 bytes of
	 * readable padding after size. Return non-zero when the unit was handed to
	 * the decoder successfully; zero makes the console send a recovery frame.
	 * frames_lost: pictures of the stream that are missing right before this one,
	 * whether they were lost or skipped (psr_session_stats counts the lost ones). */
	int32_t (PSR_CALL *video)(const uint8_t *buf, size_t size, int32_t frames_lost, int32_t frame_recovered, void *user);
	void (PSR_CALL *audio_format)(uint32_t channels, uint32_t rate, void *user);
	/* Interleaved signed 16-bit PCM; frames = samples per channel. */
	void (PSR_CALL *audio)(const int16_t *pcm, size_t frames, void *user);
	/* DualSense haptics: interleaved stereo signed 16-bit PCM at 3 kHz. */
	void (PSR_CALL *haptics)(const uint8_t *buf, size_t size, void *user);
	void (PSR_CALL *event)(const psr_event *event, void *user);
} psr_session_callbacks;

typedef struct psr_session_stats {
	double measured_bitrate_mbps;
	double packet_loss; /* 0..1, as reported to the console */
	int32_t frames_lost_total;
	int32_t reserved;
	uint64_t rtt_us;
	uint32_t mtu_in;
	uint32_t mtu_out;
} psr_session_stats;

typedef struct psr_session psr_session;

/* Resolves the host and prepares everything; no packet is sent yet.
 * On failure returns NULL and stores an error code in *error when given. */
PSR_API psr_session *PSR_CALL psr_session_create(const psr_session_config *config, const psr_session_callbacks *callbacks, void *user, int *error);

/* Internet play only, before psr_session_start: negotiates with PSN and punches
 * the control hole. Blocks for several seconds; call it from a worker thread.
 * A failed step is told by PSR_ERR_PSN_*; after psr_session_psn_cancel, chiaki's own
 * "canceled" code comes back instead. */
PSR_API int PSR_CALL psr_session_psn_connect(psr_session *session, const uint8_t *console_uid, size_t console_uid_size);
PSR_API void PSR_CALL psr_session_psn_cancel(psr_session *session, int stop_thread);

PSR_API int PSR_CALL psr_session_start(psr_session *session);

/* Asks the session to end; PSR_EVENT_QUIT follows. Safe from any thread. */
PSR_API void PSR_CALL psr_session_stop(psr_session *session);

/* Stops if needed, waits for all core threads and frees the session.
 * Never call it from one of the session's own callbacks. */
PSR_API void PSR_CALL psr_session_destroy(psr_session *session);

PSR_API int PSR_CALL psr_session_set_controller(psr_session *session, const psr_controller_state *state);
PSR_API int PSR_CALL psr_session_login_pin(psr_session *session, const char *pin);
/* Only sent while the stream is up: otherwise returns a non-zero code and sends nothing. */
PSR_API int PSR_CALL psr_session_request_idr(psr_session *session);
PSR_API int PSR_CALL psr_session_goto_bed(psr_session *session);
PSR_API int PSR_CALL psr_session_go_home(psr_session *session);
PSR_API int PSR_CALL psr_session_keyboard_set_text(psr_session *session, const char *text);
PSR_API int PSR_CALL psr_session_keyboard_accept(psr_session *session);
PSR_API int PSR_CALL psr_session_keyboard_reject(psr_session *session);

/* Microphone. Frames are 480 stereo frames (10 ms) of signed 16-bit PCM at 48 kHz. */
#define PSR_MIC_FRAME_SAMPLES 480
#define PSR_MIC_RATE 48000
#define PSR_MIC_CHANNELS 2
PSR_API int PSR_CALL psr_session_mic_connect(psr_session *session);
PSR_API int PSR_CALL psr_session_mic_set_muted(psr_session *session, int muted);
PSR_API void PSR_CALL psr_session_mic_frame(psr_session *session, const int16_t *pcm);

PSR_API void PSR_CALL psr_session_get_stats(psr_session *session, psr_session_stats *stats);

/* ------------------------------------------------------------------- motion */

/* Sensor fusion (gyro + accelerometer -> orientation) as the console expects it. */
typedef struct psr_motion psr_motion;

PSR_API psr_motion *PSR_CALL psr_motion_create(void);
PSR_API void PSR_CALL psr_motion_destroy(psr_motion *motion);
/* Acceleration in g. */
PSR_API void PSR_CALL psr_motion_accel(psr_motion *motion, float x, float y, float z, uint32_t timestamp_us);
/* Angular velocity in rad/s. */
PSR_API void PSR_CALL psr_motion_gyro(psr_motion *motion, float x, float y, float z, uint32_t timestamp_us);
/* To be called on PSR_EVENT_MOTION_RESET. */
PSR_API void PSR_CALL psr_motion_reset(psr_motion *motion);
/* Writes gyro, accel and orientation into state. */
PSR_API void PSR_CALL psr_motion_apply(psr_motion *motion, psr_controller_state *state);

/* ---------------------------------------------------------------------- PSN */

/* out must hold at least 49 bytes. */
PSR_API int PSR_CALL psr_psn_generate_duid(char *out, size_t out_size);

typedef struct psr_psn_device {
	int32_t is_ps5;
	int32_t remoteplay_enabled;
	char name[33]; /* up to 32 bytes of name, always zero terminated */
	uint8_t uid[32];
} psr_psn_device;

/* Lists the consoles linked to the PSN account. Blocking network call. */
PSR_API int PSR_CALL psr_psn_list_devices(const char *psn_token, int ps5, psr_psn_device *out, size_t max_count, size_t *count);

/* --------------------------------------------------------------------- HTTP */

typedef struct psr_http_response {
	long status;
	char *body; /* zero terminated, may contain binary data up to body_size */
	size_t body_size;
	char error[256];
} psr_http_response;

/* Small blocking HTTPS client (system certificate store). headers are complete
 * "Name: value" lines. Returns 0 when a response was received, whatever its status. */
PSR_API int PSR_CALL psr_http_request(const char *method, const char *url, const char *const *headers, size_t header_count,
		const char *body, size_t body_size, int timeout_ms, psr_http_response *response);
PSR_API void PSR_CALL psr_http_response_free(psr_http_response *response);

/* ------------------------------------------------------------------- layout */

/* The two sides of this ABI are built by different compilers. The application
 * passes the sizes it computed for every structure above; the core compares
 * them with its own. Returns 0 when they all match, otherwise 1 + the index of
 * the first mismatch. */
#define PSR_LAYOUT_SIZES { \
	(uint32_t)sizeof(psr_host_info), (uint32_t)sizeof(psr_regist_request), (uint32_t)sizeof(psr_registered_host), \
	(uint32_t)sizeof(psr_touch), (uint32_t)sizeof(psr_controller_state), (uint32_t)sizeof(psr_session_config), \
	(uint32_t)sizeof(psr_event), (uint32_t)sizeof(psr_session_callbacks), (uint32_t)sizeof(psr_session_stats), \
	(uint32_t)sizeof(psr_psn_device), (uint32_t)sizeof(psr_http_response) }

PSR_API int PSR_CALL psr_core_check_layout(const uint32_t *sizes, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* PSR_CORE_H */
