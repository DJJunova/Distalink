/*
 * Distalink core -- implementation of the C ABI declared in psr_core.h on top of
 * the chiaki-ng protocol library.
 *
 * The call sequences below deliberately follow chiaki-ng's own Qt application
 * (gui/src/streamsession.cpp, discoverymanager.cpp, qmlbackend.cpp) so that the
 * protocol library is driven exactly the way it is in the upstream client.
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#define PSR_CORE_BUILD 1
#include "psr_core.h"

#include <chiaki/common.h>
#include <chiaki/log.h>
#include <chiaki/session.h>
#include <chiaki/discoveryservice.h>
#include <chiaki/regist.h>
#include <chiaki/opusdecoder.h>
#include <chiaki/opusencoder.h>
#include <chiaki/orientation.h>
#include <chiaki/thread.h>
#include <chiaki/videoreceiver.h>
#include <chiaki/remote/holepunch.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#ifndef PSR_CHIAKI_VERSION
#define PSR_CHIAKI_VERSION "unknown"
#endif

/* ------------------------------------------------------------------ library */

static ChiakiLog g_log;
static psr_log_cb g_log_cb;
static void *g_log_user;
static LONG g_initialized;

static void log_trampoline(ChiakiLogLevel level, const char *msg, void *user)
{
	(void)user;
	psr_log_cb cb = g_log_cb;
	if(cb)
		cb((int)level, msg, g_log_user);
}

static void copy_str(char *dst, size_t dst_size, const char *src)
{
	if(!dst_size)
		return;
	if(!src)
	{
		dst[0] = '\0';
		return;
	}
	size_t len = strlen(src);
	if(len >= dst_size)
		len = dst_size - 1;
	memcpy(dst, src, len);
	dst[len] = '\0';
}

PSR_API int PSR_CALL psr_core_abi_version(void)
{
	return PSR_CORE_ABI_VERSION;
}

/* The library tells what each of its threads is for as that thread starts (the
 * hook it offers for processor affinity). Two things are done with it here:
 *
 *  - the threads a stream's delay depends on run ahead of the ordinary ones.
 *    The one that reads the stream (and hands pictures and sound over), and the
 *    one that sends the controller's state: when the processor is busy with
 *    something else, they are the ones that must not wait their turn. They work
 *    in short bursts, a few percent of one core at most, so nothing else starves.
 *    The key stream comes just behind: a packet that finds it late has to work
 *    it out on the reading thread itself;
 *
 *  - every thread gets a name, which makes a profile or a crash dump readable. */
static void name_current_thread(const wchar_t *name)
{
	typedef HRESULT(WINAPI * set_description_fn)(HANDLE, PCWSTR);
	static set_description_fn set_description;
	static LONG looked_up;
	if(!InterlockedCompareExchange(&looked_up, 1, 0))
	{
		/* Windows 10 1607 and later; nothing happens without it. */
		HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
		if(kernel)
			set_description = (set_description_fn)(void (*)(void))GetProcAddress(kernel, "SetThreadDescription");
	}
	if(set_description)
		set_description(GetCurrentThread(), name);
}

static void thread_role_cb(ChiakiThreadName role, void *user)
{
	(void)user;
	int priority = THREAD_PRIORITY_NORMAL;
	const wchar_t *name = NULL;
	switch(role)
	{
		case CHIAKI_THREAD_NAME_TAKION:
			name = L"Distalink stream receive";
			priority = THREAD_PRIORITY_HIGHEST;
			break;
		case CHIAKI_THREAD_NAME_FEEDBACK:
			name = L"Distalink controller send";
			priority = THREAD_PRIORITY_HIGHEST;
			break;
		case CHIAKI_THREAD_NAME_GKCRYPT:
			name = L"Distalink key stream";
			priority = THREAD_PRIORITY_ABOVE_NORMAL;
			break;
		case CHIAKI_THREAD_NAME_TAKION_SEND:
			name = L"Distalink stream resend";
			priority = THREAD_PRIORITY_ABOVE_NORMAL;
			break;
		case CHIAKI_THREAD_NAME_CONGESTION:
			name = L"Distalink congestion report";
			break;
		case CHIAKI_THREAD_NAME_CTRL:
			name = L"Distalink control channel";
			break;
		case CHIAKI_THREAD_NAME_SESSION:
			name = L"Distalink protocol session";
			break;
		case CHIAKI_THREAD_NAME_DISCOVERY:
		case CHIAKI_THREAD_NAME_DISCOVERY_SVC:
			name = L"Distalink discovery";
			break;
		case CHIAKI_THREAD_NAME_REGIST:
			name = L"Distalink pairing";
			break;
		case CHIAKI_THREAD_NAME_HOLEPUNCH:
			name = L"Distalink PSN connection";
			break;
		case CHIAKI_THREAD_NAME_RUDP_SEND:
			name = L"Distalink PSN resend";
			break;
		default:
			break;
	}
	if(priority != THREAD_PRIORITY_NORMAL)
		SetThreadPriority(GetCurrentThread(), priority);
	if(name)
		name_current_thread(name);
}

PSR_API int PSR_CALL psr_core_init(psr_log_cb cb, void *user, uint32_t level_mask)
{
	g_log_cb = cb;
	g_log_user = user;
	if(InterlockedCompareExchange(&g_initialized, 1, 0) != 0)
	{
		chiaki_log_set_level(&g_log, level_mask);
		return CHIAKI_ERR_SUCCESS;
	}
	chiaki_thread_set_affinity_cb(thread_role_cb, NULL);
	chiaki_log_init(&g_log, level_mask, log_trampoline, NULL);
	ChiakiErrorCode err = chiaki_lib_init();
	if(err != CHIAKI_ERR_SUCCESS)
		InterlockedExchange(&g_initialized, 0);
	return (int)err;
}

PSR_API void PSR_CALL psr_core_set_log_mask(uint32_t level_mask)
{
	chiaki_log_set_level(&g_log, level_mask);
}

PSR_API const char *PSR_CALL psr_core_protocol_version(void)
{
	return "chiaki-ng " PSR_CHIAKI_VERSION;
}

PSR_API const char *PSR_CALL psr_error_string(int code)
{
	switch(code)
	{
		case PSR_ERR_PSN_UPNP:
			return "The router could not be asked for a port (UPnP)";
		case PSR_ERR_PSN_SESSION:
			return "PlayStation Network refused the session or could not be reached";
		case PSR_ERR_PSN_LOCAL:
			return "This PC could not prepare its side of the connection";
		case PSR_ERR_PSN_CONSOLE:
			return "The console did not answer through PlayStation Network";
		default:
			return chiaki_error_string((ChiakiErrorCode)code);
	}
}

PSR_API int PSR_CALL psr_core_check_layout(const uint32_t *sizes, size_t count)
{
	static const uint32_t own[] = PSR_LAYOUT_SIZES;
	const size_t own_count = sizeof(own) / sizeof(own[0]);
	if(!sizes || count != own_count)
		return (int)own_count + 1;
	for(size_t i = 0; i < own_count; i++)
	{
		if(sizes[i] != own[i])
			return (int)i + 1;
	}
	return 0;
}

/* ---------------------------------------------------------------- discovery */

#define PSR_DISCOVERY_PING_MS 500
#define PSR_DISCOVERY_HOSTS_MAX 16
#define PSR_DISCOVERY_DROP_PINGS 3

struct psr_discovery
{
	ChiakiDiscoveryService service;
	psr_discovery_cb cb;
	void *user;
};

static void discovery_hosts_cb(ChiakiDiscoveryHost *hosts, size_t hosts_count, void *user)
{
	psr_discovery *discovery = user;
	if(!discovery->cb)
		return;

	psr_host_info *out = NULL;
	if(hosts_count)
	{
		out = calloc(hosts_count, sizeof(psr_host_info));
		if(!out)
			return;
	}
	for(size_t i = 0; i < hosts_count; i++)
	{
		ChiakiDiscoveryHost *h = &hosts[i];
		psr_host_info *o = &out[i];
		switch(h->state)
		{
			case CHIAKI_DISCOVERY_HOST_STATE_READY:
				o->state = PSR_HOST_STATE_READY;
				break;
			case CHIAKI_DISCOVERY_HOST_STATE_STANDBY:
				o->state = PSR_HOST_STATE_STANDBY;
				break;
			default:
				o->state = PSR_HOST_STATE_UNKNOWN;
				break;
		}
		o->is_ps5 = chiaki_discovery_host_is_ps5(h) ? 1 : 0;
		/* An answer only has to carry a host id: without a system version the
		 * library's own conversion would read a null pointer. */
		o->target = h->system_version
				? (int32_t)chiaki_discovery_host_system_version_target(h)
				: (o->is_ps5 ? PSR_TARGET_PS5_UNKNOWN : PSR_TARGET_PS4_UNKNOWN);
		o->request_port = h->host_request_port;
		copy_str(o->addr, sizeof(o->addr), h->host_addr);
		copy_str(o->name, sizeof(o->name), h->host_name);
		copy_str(o->type, sizeof(o->type), h->host_type);
		copy_str(o->id, sizeof(o->id), h->host_id);
		copy_str(o->system_version, sizeof(o->system_version), h->system_version);
		copy_str(o->protocol_version, sizeof(o->protocol_version), h->device_discovery_protocol_version);
		copy_str(o->running_app_titleid, sizeof(o->running_app_titleid), h->running_app_titleid);
		copy_str(o->running_app_name, sizeof(o->running_app_name), h->running_app_name);
	}
	discovery->cb(out, hosts_count, discovery->user);
	free(out);
}

/* Directed broadcast address of every Ethernet / Wi-Fi interface. */
static size_t collect_broadcast_addrs(struct sockaddr_storage **out)
{
	*out = NULL;
	ULONG buf_len = sizeof(IP_ADAPTER_INFO);
	IP_ADAPTER_INFO *adapters = malloc(buf_len);
	if(!adapters)
		return 0;
	if(GetAdaptersInfo(adapters, &buf_len) == ERROR_BUFFER_OVERFLOW)
	{
		free(adapters);
		adapters = malloc(buf_len);
		if(!adapters)
			return 0;
	}
	if(GetAdaptersInfo(adapters, &buf_len) != NO_ERROR)
	{
		free(adapters);
		return 0;
	}

	size_t capacity = 8, count = 0;
	struct sockaddr_storage *list = calloc(capacity, sizeof(struct sockaddr_storage));
	if(!list)
	{
		free(adapters);
		return 0;
	}

	for(IP_ADAPTER_INFO *adapter = adapters; adapter; adapter = adapter->Next)
	{
		if(adapter->Type != IF_TYPE_IEEE80211 && adapter->Type != MIB_IF_TYPE_ETHERNET)
			continue;
		for(IP_ADDR_STRING *str = &adapter->IpAddressList; str; str = str->Next)
		{
			if(str->IpAddress.String[0] == '\0' || strcmp(str->IpAddress.String, "0.0.0.0") == 0)
				continue;
			uint8_t address[4] = { 0 }, mask[4] = { 0 }, broadcast[4];
			if(inet_pton(AF_INET, str->IpAddress.String, address) != 1)
				continue;
			if(inet_pton(AF_INET, str->IpMask.String, mask) != 1)
				continue;
			for(int i = 0; i < 4; i++)
				broadcast[i] = address[i] | (uint8_t)~mask[i];

			struct sockaddr_in in_addr;
			memset(&in_addr, 0, sizeof(in_addr));
			in_addr.sin_family = AF_INET;
			memcpy(&in_addr.sin_addr.s_addr, broadcast, 4);

			bool known = false;
			for(size_t i = 0; i < count; i++)
			{
				if(((struct sockaddr_in *)&list[i])->sin_addr.s_addr == in_addr.sin_addr.s_addr)
				{
					known = true;
					break;
				}
			}
			if(known)
				continue;
			if(count == capacity)
			{
				/* (the capacity only changes once the block has: on failure the list
				 * keeps what it has, and no other adapter is looked at) */
				const size_t grown_capacity = capacity * 2;
				struct sockaddr_storage *grown = realloc(list, grown_capacity * sizeof(struct sockaddr_storage));
				if(!grown)
					goto done;
				list = grown;
				capacity = grown_capacity;
			}
			memset(&list[count], 0, sizeof(struct sockaddr_storage));
			memcpy(&list[count], &in_addr, sizeof(in_addr));
			count++;
		}
	}
done:
	free(adapters);
	if(!count)
	{
		free(list);
		return 0;
	}
	*out = list;
	return count;
}

PSR_API psr_discovery *PSR_CALL psr_discovery_start_lan(uint32_t ping_ms, psr_discovery_cb cb, void *user)
{
	psr_discovery *discovery = calloc(1, sizeof(psr_discovery));
	if(!discovery)
		return NULL;
	discovery->cb = cb;
	discovery->user = user;

	ChiakiDiscoveryServiceOptions options;
	memset(&options, 0, sizeof(options));
	options.ping_ms = ping_ms ? ping_ms : PSR_DISCOVERY_PING_MS;
	options.hosts_max = PSR_DISCOVERY_HOSTS_MAX;
	options.host_drop_pings = PSR_DISCOVERY_DROP_PINGS;
	options.cb = discovery_hosts_cb;
	options.cb_user = discovery;

	struct sockaddr_in in_addr;
	memset(&in_addr, 0, sizeof(in_addr));
	in_addr.sin_family = AF_INET;
	in_addr.sin_addr.s_addr = 0xffffffff; /* 255.255.255.255 */
	struct sockaddr_storage addr;
	memset(&addr, 0, sizeof(addr));
	memcpy(&addr, &in_addr, sizeof(in_addr));
	options.send_addr = &addr;
	options.send_addr_size = sizeof(in_addr);
	options.send_host = NULL;

	struct sockaddr_storage *broadcasts = NULL;
	options.broadcast_num = collect_broadcast_addrs(&broadcasts);
	options.broadcast_addrs = broadcasts;
	if(!options.broadcast_num)
		CHIAKI_LOGW(&g_log, "Discovery: no Ethernet or Wi-Fi broadcast address found");

	ChiakiErrorCode err = chiaki_discovery_service_init(&discovery->service, &options, &g_log);
	free(broadcasts);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "Discovery: failed to start LAN service: %s", chiaki_error_string(err));
		free(discovery);
		return NULL;
	}
	return discovery;
}

PSR_API psr_discovery *PSR_CALL psr_discovery_start_host(const char *host, uint32_t ping_ms, psr_discovery_cb cb, void *user)
{
	if(!host || !*host)
		return NULL;
	psr_discovery *discovery = calloc(1, sizeof(psr_discovery));
	if(!discovery)
		return NULL;
	discovery->cb = cb;
	discovery->user = user;

	char *host_copy = _strdup(host);
	if(!host_copy)
	{
		free(discovery);
		return NULL;
	}

	ChiakiDiscoveryServiceOptions options;
	memset(&options, 0, sizeof(options));
	options.ping_ms = ping_ms ? ping_ms : PSR_DISCOVERY_PING_MS;
	options.ping_initial_ms = options.ping_ms;
	options.hosts_max = 1;
	options.host_drop_pings = PSR_DISCOVERY_DROP_PINGS;
	options.cb = discovery_hosts_cb;
	options.cb_user = discovery;
	options.send_host = host_copy;

	struct sockaddr_storage addr;
	memset(&addr, 0, sizeof(addr));
	if(strchr(host_copy, ':'))
	{
		addr.ss_family = AF_INET6;
		options.send_addr_size = sizeof(struct sockaddr_in6);
	}
	else
	{
		addr.ss_family = AF_INET;
		options.send_addr_size = sizeof(struct sockaddr_in);
	}
	options.send_addr = &addr;

	ChiakiErrorCode err = chiaki_discovery_service_init(&discovery->service, &options, &g_log);
	free(host_copy);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "Discovery: failed to start service for %s: %s", host, chiaki_error_string(err));
		free(discovery);
		return NULL;
	}
	return discovery;
}

PSR_API void PSR_CALL psr_discovery_stop(psr_discovery *discovery)
{
	if(!discovery)
		return;
	chiaki_discovery_service_fini(&discovery->service);
	free(discovery);
}

/* The credential is the registration key text read as a hexadecimal number. */
static bool wakeup_credential(const char *regist_key, uint64_t *credential)
{
	char key[17];
	copy_str(key, sizeof(key), regist_key);
	char *end = NULL;
	*credential = strtoull(key, &end, 16);
	return end != key;
}

PSR_API int PSR_CALL psr_wakeup(const char *host, const char *regist_key, int ps5)
{
	uint64_t credential = 0;
	if(!host || !regist_key || !wakeup_credential(regist_key, &credential))
		return CHIAKI_ERR_INVALID_DATA;
	return (int)chiaki_discovery_wakeup(&g_log, NULL, host, credential, ps5 != 0);
}

PSR_API int PSR_CALL psr_discovery_wakeup(psr_discovery *discovery, const char *host, const char *regist_key, int ps5)
{
	uint64_t credential = 0;
	if(!discovery || !host || !regist_key || !wakeup_credential(regist_key, &credential))
		return CHIAKI_ERR_INVALID_DATA;
	/* The service's own socket, as the reference client does when its discovery
	 * runs: the service's threads send their pings and read the answers on it
	 * meanwhile, which a datagram socket allows. */
	return (int)chiaki_discovery_wakeup(&g_log, &discovery->service.discovery, host, credential, ps5 != 0);
}

/* ------------------------------------------------------------- registration */

struct psr_regist
{
	ChiakiRegist regist;
	psr_regist_cb cb;
	void *user;
};

static void convert_registered_host(psr_registered_host *out, const ChiakiRegisteredHost *in)
{
	memset(out, 0, sizeof(*out));
	out->target = (int32_t)in->target;
	memcpy(out->ap_ssid, in->ap_ssid, sizeof(out->ap_ssid));
	memcpy(out->ap_bssid, in->ap_bssid, sizeof(out->ap_bssid));
	memcpy(out->ap_key, in->ap_key, sizeof(out->ap_key));
	memcpy(out->ap_name, in->ap_name, sizeof(out->ap_name));
	memcpy(out->server_mac, in->server_mac, sizeof(out->server_mac));
	memcpy(out->server_nickname, in->server_nickname, sizeof(out->server_nickname));
	memcpy(out->rp_regist_key, in->rp_regist_key, sizeof(out->rp_regist_key));
	out->rp_key_type = in->rp_key_type;
	memcpy(out->rp_key, in->rp_key, sizeof(out->rp_key));
	out->console_pin = in->console_pin;
}

static void regist_event_cb(ChiakiRegistEvent *event, void *user)
{
	psr_regist *regist = user;
	if(!regist->cb)
		return;
	switch(event->type)
	{
		case CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS:
		{
			if(!event->registered_host)
			{
				regist->cb(PSR_REGIST_FAILED, NULL, regist->user);
				break;
			}
			psr_registered_host host;
			convert_registered_host(&host, event->registered_host);
			regist->cb(PSR_REGIST_SUCCESS, &host, regist->user);
			break;
		}
		case CHIAKI_REGIST_EVENT_TYPE_FINISHED_CANCELED:
			regist->cb(PSR_REGIST_CANCELED, NULL, regist->user);
			break;
		default:
			regist->cb(PSR_REGIST_FAILED, NULL, regist->user);
			break;
	}
}

PSR_API psr_regist *PSR_CALL psr_regist_start(const psr_regist_request *request, psr_regist_cb cb, void *user)
{
	if(!request || !request->host)
		return NULL;
	psr_regist *regist = calloc(1, sizeof(psr_regist));
	if(!regist)
		return NULL;
	regist->cb = cb;
	regist->user = user;

	ChiakiRegistInfo info;
	memset(&info, 0, sizeof(info));
	info.target = (ChiakiTarget)request->target;
	info.host = request->host;
	info.broadcast = request->broadcast != 0;
	info.psn_online_id = (request->psn_online_id && *request->psn_online_id) ? request->psn_online_id : NULL;
	memcpy(info.psn_account_id, request->psn_account_id, CHIAKI_PSN_ACCOUNT_ID_SIZE);
	info.pin = request->pin;
	info.console_pin = request->console_pin;
	info.holepunch_info = NULL;
	info.rudp = NULL;

	ChiakiErrorCode err = chiaki_regist_start(&regist->regist, &g_log, &info, regist_event_cb, regist);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "Regist: failed to start: %s", chiaki_error_string(err));
		free(regist);
		return NULL;
	}
	return regist;
}

PSR_API void PSR_CALL psr_regist_free(psr_regist *regist)
{
	if(!regist)
		return;
	chiaki_regist_stop(&regist->regist);
	chiaki_regist_fini(&regist->regist);
	free(regist);
}

/* ------------------------------------------------------------------ session */

struct psr_session
{
	ChiakiSession session;
	ChiakiOpusDecoder opus_decoder;
	ChiakiOpusEncoder opus_encoder;
	psr_session_callbacks cb;
	void *user;
	ChiakiHolepunchSession holepunch; /* owned by the chiaki session once it is initialised */
	bool ps5;
	bool started;
	volatile LONG frames_lost_total;
	int32_t picture_last; /* number of the last picture handed over (-1: none yet) */
};

PSR_API void PSR_CALL psr_controller_state_idle(psr_controller_state *state)
{
	if(!state)
		return;
	memset(state, 0, sizeof(*state));
	state->touches[0].id = -1;
	state->touches[1].id = -1;
	state->accel_y = 1.0f;
	state->orient_w = 1.0f;
}

static void to_chiaki_state(ChiakiControllerState *out, const psr_controller_state *in)
{
	out->buttons = in->buttons;
	out->l2_state = in->l2;
	out->r2_state = in->r2;
	out->left_x = in->left_x;
	out->left_y = in->left_y;
	out->right_x = in->right_x;
	out->right_y = in->right_y;
	out->touch_id_next = in->touch_id_next;
	for(size_t i = 0; i < CHIAKI_CONTROLLER_TOUCHES_MAX; i++)
	{
		out->touches[i].x = in->touches[i].x;
		out->touches[i].y = in->touches[i].y;
		out->touches[i].id = in->touches[i].id;
	}
	out->gyro_x = in->gyro_x;
	out->gyro_y = in->gyro_y;
	out->gyro_z = in->gyro_z;
	out->accel_x = in->accel_x;
	out->accel_y = in->accel_y;
	out->accel_z = in->accel_z;
	out->orient_x = in->orient_x;
	out->orient_y = in->orient_y;
	out->orient_z = in->orient_z;
	out->orient_w = in->orient_w;
}

/* How many pictures of the stream are missing right before the one being handed
 * over, by the numbers they carry. The library's own count (frames_lost) leaves
 * out those it skips while it waits for a key picture, which are as many instants
 * of the game nobody sees. The header of the stream comes the same way without
 * being a picture: the number is then still that of the one before. (Called on the
 * thread that receives, from inside the receiver itself.) */
static int32_t pictures_missing(psr_session *s, int32_t frames_lost)
{
	const ChiakiVideoReceiver *receiver = s->session.stream_connection.video_receiver;
	if(!receiver || receiver->frame_index_cur < 0)
		return 0;
	const int32_t number = (ChiakiSeqNum16)receiver->frame_index_cur;
	const int32_t last = s->picture_last;
	if(number == last)
		return 0;
	s->picture_last = number;
	if(last < 0)
		return 0;
	const int32_t distance = (ChiakiSeqNum16)(number - last);
	return distance < 0x8000 ? distance - 1 : frames_lost;
}

static bool session_video_cb(uint8_t *buf, size_t buf_size, int32_t frames_lost, bool frame_recovered, void *user)
{
	psr_session *s = user;
	if(frames_lost > 0)
		InterlockedExchangeAdd(&s->frames_lost_total, frames_lost);
	const int32_t missing = pictures_missing(s, frames_lost);
	if(!s->cb.video)
		return true;
	return s->cb.video(buf, buf_size, missing, frame_recovered ? 1 : 0, s->user) != 0;
}

static void session_audio_settings_cb(uint32_t channels, uint32_t rate, void *user)
{
	psr_session *s = user;
	if(s->cb.audio_format)
		s->cb.audio_format(channels, rate, s->user);
}

static void session_audio_frame_cb(int16_t *buf, size_t samples_count, void *user)
{
	psr_session *s = user;
	if(s->cb.audio)
		s->cb.audio(buf, samples_count, s->user);
}

static void session_haptics_frame_cb(uint8_t *buf, size_t buf_size, void *user)
{
	psr_session *s = user;
	if(s->cb.haptics)
		s->cb.haptics(buf, buf_size, s->user);
}

static void emit_event(psr_session *s, const psr_event *event)
{
	if(s->cb.event)
		s->cb.event(event, s->user);
}

static void session_cant_display_cb(void *user, bool cant_display)
{
	psr_session *s = user;
	psr_event out;
	memset(&out, 0, sizeof(out));
	out.type = PSR_EVENT_CANT_DISPLAY;
	out.i0 = cant_display ? 1 : 0;
	emit_event(s, &out);
}

/* from_stream_thread: asked by the library's own stream thread (an event it
 * sends), which keeps the stream's connection open while it runs. From any
 * other thread the request must not reach a connection that is closing: the
 * library closes it, deleting its locks, before the end of the session is
 * reported, so a request in between would lock deleted critical sections. It
 * clears feedback_sender_active under feedback_sender_mutex before it closes
 * anything, and cannot get past that lock while it is held here. */
static int request_idr(psr_session *s, bool from_stream_thread)
{
	ChiakiStreamConnection *connection = &s->session.stream_connection;
	ChiakiErrorCode err;
	if(from_stream_thread)
		err = chiaki_session_request_idr(&s->session);
	else
	{
		err = chiaki_mutex_lock(&connection->feedback_sender_mutex);
		if(err != CHIAKI_ERR_SUCCESS)
			return (int)err;
		const bool live = connection->feedback_sender_active;
		if(live)
			err = chiaki_session_request_idr(&s->session);
		/* (released before state_mutex is taken below: the library takes the two
		 * the other way round) */
		chiaki_mutex_unlock(&connection->feedback_sender_mutex);
		if(!live)
			return CHIAKI_ERR_DISCONNECTED; /* no stream (yet, or any more): nothing to ask */
	}
	if(err == CHIAKI_ERR_SUCCESS)
	{
		/* The receiver is freed under this mutex when the stream ends, which may
		 * happen at any moment on the session's own thread. */
		if(chiaki_mutex_lock(&connection->state_mutex) == CHIAKI_ERR_SUCCESS)
		{
			ChiakiVideoReceiver *receiver = connection->video_receiver;
			if(receiver)
				chiaki_video_receiver_set_waiting_for_idr(receiver, true);
			chiaki_mutex_unlock(&connection->state_mutex);
		}
	}
	else
		CHIAKI_LOGW(&g_log, "Session: failed to request an IDR frame: %s", chiaki_error_string(err));
	return (int)err;
}

static void session_event_cb(ChiakiEvent *event, void *user)
{
	psr_session *s = user;
	psr_event out;
	memset(&out, 0, sizeof(out));
	psr_registered_host registered;

	switch(event->type)
	{
		case CHIAKI_EVENT_CONNECTED:
			out.type = PSR_EVENT_CONNECTED;
			break;
		case CHIAKI_EVENT_QUIT:
			out.type = PSR_EVENT_QUIT;
			out.i0 = (int32_t)event->quit.reason;
			out.i1 = chiaki_quit_reason_is_error(event->quit.reason) ? 1 : 0;
			out.text = event->quit.reason_str;
			break;
		case CHIAKI_EVENT_LOGIN_PIN_REQUEST:
			out.type = PSR_EVENT_LOGIN_PIN_REQUEST;
			out.i0 = event->login_pin_request.pin_incorrect ? 1 : 0;
			break;
		case CHIAKI_EVENT_HOLEPUNCH:
			out.type = PSR_EVENT_HOLEPUNCH;
			out.i0 = event->data_holepunch.finished ? 1 : 0;
			break;
		case CHIAKI_EVENT_REGIST:
			out.type = PSR_EVENT_REGIST;
			convert_registered_host(&registered, &event->host);
			out.registered = &registered;
			break;
		case CHIAKI_EVENT_NICKNAME_RECEIVED:
			out.type = PSR_EVENT_NICKNAME;
			out.text = event->server_nickname;
			break;
		case CHIAKI_EVENT_KEYBOARD_OPEN:
			out.type = PSR_EVENT_KEYBOARD_OPEN;
			out.text = event->keyboard.text_str; /* what the field already holds, if anything */
			break;
		case CHIAKI_EVENT_KEYBOARD_TEXT_CHANGE:
			out.type = PSR_EVENT_KEYBOARD_TEXT;
			out.text = event->keyboard.text_str;
			break;
		case CHIAKI_EVENT_KEYBOARD_REMOTE_CLOSE:
			out.type = PSR_EVENT_KEYBOARD_CLOSE;
			break;
		case CHIAKI_EVENT_RUMBLE:
			out.type = PSR_EVENT_RUMBLE;
			out.rumble_left = event->rumble.left;
			out.rumble_right = event->rumble.right;
			break;
		case CHIAKI_EVENT_TRIGGER_EFFECTS:
			out.type = PSR_EVENT_TRIGGER_EFFECTS;
			out.trigger_type_left = event->trigger_effects.type_left;
			out.trigger_type_right = event->trigger_effects.type_right;
			memcpy(out.trigger_left, event->trigger_effects.left, sizeof(out.trigger_left));
			memcpy(out.trigger_right, event->trigger_effects.right, sizeof(out.trigger_right));
			break;
		case CHIAKI_EVENT_MOTION_RESET:
			out.type = PSR_EVENT_MOTION_RESET;
			break;
		case CHIAKI_EVENT_LED_COLOR:
			out.type = PSR_EVENT_LED_COLOR;
			memcpy(out.led, event->led_state, sizeof(out.led));
			break;
		case CHIAKI_EVENT_PLAYER_INDEX:
			out.type = PSR_EVENT_PLAYER_INDEX;
			out.i0 = event->player_index;
			break;
		case CHIAKI_EVENT_HAPTIC_INTENSITY:
			out.type = PSR_EVENT_HAPTIC_INTENSITY;
			out.i0 = (int32_t)event->intensity;
			break;
		case CHIAKI_EVENT_TRIGGER_INTENSITY:
			out.type = PSR_EVENT_TRIGGER_INTENSITY;
			out.i0 = (int32_t)event->intensity;
			break;
		case CHIAKI_EVENT_VIDEO_FEC_FAILURE:
			/* Same reaction as upstream: if the library could not send the
			 * request itself, send it again from here. */
			if(!event->video_fec_failure.idr_request_sent)
				request_idr(s, true);
			out.type = PSR_EVENT_VIDEO_FEC_FAILURE;
			out.i0 = event->video_fec_failure.frame_index;
			out.i1 = event->video_fec_failure.idr_request_sent ? 1 : 0;
			break;
		default:
			return;
	}
	emit_event(s, &out);
}

PSR_API psr_session *PSR_CALL psr_session_create(const psr_session_config *config, const psr_session_callbacks *callbacks, void *user, int *error)
{
	if(error)
		*error = CHIAKI_ERR_UNKNOWN;
	if(!config || !callbacks || (!config->psn_token && (!config->host || !*config->host)))
	{
		if(error)
			*error = CHIAKI_ERR_INVALID_DATA;
		return NULL;
	}

	psr_session *s = calloc(1, sizeof(psr_session));
	if(!s)
	{
		if(error)
			*error = CHIAKI_ERR_MEMORY;
		return NULL;
	}
	s->cb = *callbacks;
	s->user = user;
	s->ps5 = chiaki_target_is_ps5((ChiakiTarget)config->target);
	s->picture_last = -1;

	ChiakiConnectInfo info;
	memset(&info, 0, sizeof(info));
	info.ps5 = s->ps5;
	info.host = config->host ? config->host : "";
	info.video_profile.width = config->width;
	info.video_profile.height = config->height;
	info.video_profile.max_fps = config->max_fps;
	info.video_profile.bitrate = config->bitrate_kbps;
	/* PS4 only streams H.264. */
	info.video_profile.codec = s->ps5 ? (ChiakiCodec)config->codec : CHIAKI_CODEC_H264;
	if(s->ps5)
	{
		info.video_profile.dynamic_range = config->dynamic_range == PSR_RANGE_SDR || config->dynamic_range == PSR_RANGE_HDR
				? (unsigned int)config->dynamic_range : 0;
		info.video_profile.streaming_type = config->streaming_type > 0 && config->streaming_type <= 3
				? (unsigned int)config->streaming_type : 0;
	}
	info.video_profile_auto_downgrade = true;
	/* When set, the console leaves text entry to this side: it announces each text
	 * field instead of showing its own keyboard (see PSR_EVENT_KEYBOARD_*). */
	info.enable_keyboard = config->enable_keyboard != 0;
	info.enable_dualsense = config->enable_dualsense != 0;
	info.enable_idr_on_fec_failure = config->enable_idr_on_fec_failure != 0;
	info.packet_loss_max = config->packet_loss_max;
	info.auto_regist = config->auto_regist != 0;
	info.audio_video_disabled = (ChiakiDisableAudioVideo)((config->disable_audio ? CHIAKI_AUDIO_DISABLED : 0)
			| (config->disable_video ? CHIAKI_VIDEO_DISABLED : 0));
	info.holepunch_session = NULL;
	info.rudp_sock = NULL;

	if(config->psn_token && *config->psn_token)
	{
		s->holepunch = chiaki_holepunch_session_init(config->psn_token, &g_log);
		if(!s->holepunch)
		{
			CHIAKI_LOGE(&g_log, "Session: failed to initialise the PSN connection");
			free(s);
			if(error)
				*error = CHIAKI_ERR_MEMORY;
			return NULL;
		}
		chiaki_holepunch_session_force_port_guessing(s->holepunch, config->port_guessing != 0);
		chiaki_holepunch_session_set_port_guessing_ports(s->holepunch, config->port_guess_count);
		chiaki_holepunch_session_set_port_guessing_socks(s->holepunch, config->port_guess_sockets);
		info.holepunch_session = s->holepunch;
		memcpy(info.psn_account_id, config->psn_account_id, CHIAKI_PSN_ACCOUNT_ID_SIZE);
	}
	else
	{
		memcpy(info.regist_key, config->regist_key, sizeof(info.regist_key));
		memcpy(info.morning, config->morning, sizeof(info.morning));
	}

	chiaki_opus_decoder_init(&s->opus_decoder, &g_log);
	chiaki_opus_encoder_init(&s->opus_encoder, &g_log);

	/* On failure chiaki_session_init releases the PSN session itself. */
	ChiakiErrorCode err = chiaki_session_init(&s->session, &info, &g_log);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "Session: init failed: %s", chiaki_error_string(err));
		chiaki_opus_decoder_fini(&s->opus_decoder);
		chiaki_opus_encoder_fini(&s->opus_encoder);
		free(s);
		if(error)
			*error = (int)err;
		return NULL;
	}

	ChiakiCtrlDisplaySink display_sink;
	display_sink.user = s;
	display_sink.cantdisplay_cb = session_cant_display_cb;
	chiaki_session_ctrl_set_display_sink(&s->session, &display_sink);

	chiaki_opus_decoder_set_cb(&s->opus_decoder, session_audio_settings_cb, session_audio_frame_cb, s);
	ChiakiAudioSink audio_sink;
	chiaki_opus_decoder_get_sink(&s->opus_decoder, &audio_sink);
	chiaki_session_set_audio_sink(&s->session, &audio_sink);

	ChiakiAudioHeader mic_header;
	chiaki_audio_header_set(&mic_header, PSR_MIC_CHANNELS, 16, PSR_MIC_RATE, PSR_MIC_FRAME_SAMPLES);
	chiaki_opus_encoder_header(&mic_header, &s->opus_encoder, &s->session);

	if(info.enable_dualsense)
	{
		ChiakiAudioSink haptics_sink;
		memset(&haptics_sink, 0, sizeof(haptics_sink));
		haptics_sink.user = s;
		haptics_sink.frame_cb = session_haptics_frame_cb;
		chiaki_session_set_haptics_sink(&s->session, &haptics_sink);
	}

	chiaki_session_set_video_sample_cb(&s->session, session_video_cb, s);
	chiaki_session_set_event_cb(&s->session, session_event_cb, s);

	if(error)
		*error = CHIAKI_ERR_SUCCESS;
	return s;
}

/* The step that failed (PSR_ERR_PSN_*) rather than the library's code, which says
 * "network error" for nearly everything here. A cancellation stays what it is. */
static int psn_step_error(ChiakiErrorCode err, int step_error)
{
	return err == CHIAKI_ERR_CANCELED ? (int)err : step_error;
}

PSR_API int PSR_CALL psr_session_psn_connect(psr_session *s, const uint8_t *console_uid, size_t console_uid_size)
{
	if(!s || !s->holepunch || !console_uid || console_uid_size != 32)
		return CHIAKI_ERR_INVALID_DATA;

	ChiakiHolepunchConsoleType type = s->ps5 ? CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5 : CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS4;
	ChiakiErrorCode err = chiaki_holepunch_upnp_discover(s->holepunch);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "PSN: UPnP discovery failed: %s", chiaki_error_string(err));
		return psn_step_error(err, PSR_ERR_PSN_UPNP);
	}
	/* (the push notification connection and the session itself: what PSN refuses
	 * when it does not want this client or this account) */
	err = chiaki_holepunch_session_create(s->holepunch);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "PSN: failed to create the session: %s", chiaki_error_string(err));
		return psn_step_error(err, PSR_ERR_PSN_SESSION);
	}
	err = holepunch_session_create_offer(s->holepunch);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "PSN: failed to create the offer for the control connection: %s", chiaki_error_string(err));
		return psn_step_error(err, PSR_ERR_PSN_LOCAL);
	}
	err = chiaki_holepunch_session_start(s->holepunch, console_uid, type);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "PSN: failed to start the session: %s", chiaki_error_string(err));
		return psn_step_error(err, PSR_ERR_PSN_CONSOLE);
	}
	err = chiaki_holepunch_session_punch_hole(s->holepunch, CHIAKI_HOLEPUNCH_PORT_TYPE_CTRL);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(&g_log, "PSN: failed to punch the hole for the control connection: %s", chiaki_error_string(err));
		return psn_step_error(err, PSR_ERR_PSN_CONSOLE);
	}
	CHIAKI_LOGI(&g_log, "PSN: control connection established");
	return CHIAKI_ERR_SUCCESS;
}

PSR_API void PSR_CALL psr_session_psn_cancel(psr_session *s, int stop_thread)
{
	if(s && s->holepunch)
		chiaki_holepunch_main_thread_cancel(s->holepunch, stop_thread != 0);
}

PSR_API int PSR_CALL psr_session_start(psr_session *s)
{
	if(!s)
		return CHIAKI_ERR_INVALID_DATA;
	if(s->started)
		return CHIAKI_ERR_SUCCESS;
	ChiakiErrorCode err = chiaki_session_start(&s->session);
	if(err == CHIAKI_ERR_SUCCESS)
		s->started = true;
	return (int)err;
}

PSR_API void PSR_CALL psr_session_stop(psr_session *s)
{
	if(s)
		chiaki_session_stop(&s->session);
}

PSR_API void PSR_CALL psr_session_destroy(psr_session *s)
{
	if(!s)
		return;
	if(s->started)
	{
		chiaki_session_stop(&s->session);
		chiaki_session_join(&s->session);
	}
	chiaki_session_fini(&s->session);
	chiaki_opus_decoder_fini(&s->opus_decoder);
	chiaki_opus_encoder_fini(&s->opus_encoder);
	free(s);
}

PSR_API int PSR_CALL psr_session_set_controller(psr_session *s, const psr_controller_state *state)
{
	if(!s || !state)
		return CHIAKI_ERR_INVALID_DATA;
	ChiakiControllerState chiaki_state;
	chiaki_controller_state_set_idle(&chiaki_state);
	to_chiaki_state(&chiaki_state, state);
	return (int)chiaki_session_set_controller_state(&s->session, &chiaki_state);
}

PSR_API int PSR_CALL psr_session_login_pin(psr_session *s, const char *pin)
{
	if(!s || !pin)
		return CHIAKI_ERR_INVALID_DATA;
	return (int)chiaki_session_set_login_pin(&s->session, (const uint8_t *)pin, strlen(pin));
}

PSR_API int PSR_CALL psr_session_request_idr(psr_session *s)
{
	if(!s)
		return CHIAKI_ERR_INVALID_DATA;
	return request_idr(s, false);
}

PSR_API int PSR_CALL psr_session_goto_bed(psr_session *s)
{
	return s ? (int)chiaki_session_goto_bed(&s->session) : CHIAKI_ERR_INVALID_DATA;
}

/* CTRL_MESSAGE_TYPE_GO_HOME in the library's ctrl.c, with the payload of its
 * ctrl_message_go_home. */
#define PSR_CTRL_MESSAGE_GO_HOME 0x14

PSR_API int PSR_CALL psr_session_go_home(psr_session *s)
{
	if(!s)
		return CHIAKI_ERR_INVALID_DATA;
	/* chiaki_session_go_home writes on the control connection from the calling
	 * thread, while the control thread writes its own messages there (heartbeat
	 * replies): the message counter is not locked and header and payload go out
	 * in two writes, so the two could mix and the console lose the control
	 * channel. Queued, the control thread sends it like goto_bed or the keyboard. */
	static const uint8_t home[0x10] = { 0x00, 0xff };
	return (int)chiaki_ctrl_send_message(&s->session.ctrl, PSR_CTRL_MESSAGE_GO_HOME, home, sizeof(home));
}

PSR_API int PSR_CALL psr_session_keyboard_set_text(psr_session *s, const char *text)
{
	if(!s || !text)
		return CHIAKI_ERR_INVALID_DATA;
	return (int)chiaki_session_keyboard_set_text(&s->session, text);
}

PSR_API int PSR_CALL psr_session_keyboard_accept(psr_session *s)
{
	return s ? (int)chiaki_session_keyboard_accept(&s->session) : CHIAKI_ERR_INVALID_DATA;
}

PSR_API int PSR_CALL psr_session_keyboard_reject(psr_session *s)
{
	return s ? (int)chiaki_session_keyboard_reject(&s->session) : CHIAKI_ERR_INVALID_DATA;
}

PSR_API int PSR_CALL psr_session_mic_connect(psr_session *s)
{
	return s ? (int)chiaki_session_connect_microphone(&s->session) : CHIAKI_ERR_INVALID_DATA;
}

PSR_API int PSR_CALL psr_session_mic_set_muted(psr_session *s, int muted)
{
	if(!s)
		return CHIAKI_ERR_INVALID_DATA;
	/* The library takes the state the microphone is in *before* the toggle. */
	return (int)chiaki_session_toggle_microphone(&s->session, muted == 0);
}

PSR_API void PSR_CALL psr_session_mic_frame(psr_session *s, const int16_t *pcm)
{
	if(!s || !pcm)
		return;
	chiaki_opus_encoder_frame((int16_t *)pcm, &s->opus_encoder);
}

PSR_API void PSR_CALL psr_session_get_stats(psr_session *s, psr_session_stats *stats)
{
	if(!stats)
		return;
	memset(stats, 0, sizeof(*stats));
	if(!s)
		return;
	stats->measured_bitrate_mbps = s->session.stream_connection.measured_bitrate;
	stats->packet_loss = s->session.stream_connection.congestion_control.packet_loss;
	stats->frames_lost_total = (int32_t)s->frames_lost_total;
	stats->rtt_us = s->session.rtt_us;
	stats->mtu_in = s->session.mtu_in;
	stats->mtu_out = s->session.mtu_out;
}

/* ------------------------------------------------------------------- motion */

struct psr_motion
{
	ChiakiOrientationTracker tracker;
	ChiakiAccelNewZero accel_zero;
	ChiakiAccelNewZero real_accel;
	uint32_t last_timestamp_us;
};

static void motion_init(psr_motion *motion)
{
	chiaki_orientation_tracker_init(&motion->tracker);
	chiaki_accel_new_zero_set_inactive(&motion->accel_zero, false);
	chiaki_accel_new_zero_set_inactive(&motion->real_accel, true);
	motion->last_timestamp_us = 0;
}

PSR_API psr_motion *PSR_CALL psr_motion_create(void)
{
	psr_motion *motion = calloc(1, sizeof(psr_motion));
	if(motion)
		motion_init(motion);
	return motion;
}

PSR_API void PSR_CALL psr_motion_destroy(psr_motion *motion)
{
	free(motion);
}

PSR_API void PSR_CALL psr_motion_accel(psr_motion *motion, float x, float y, float z, uint32_t timestamp_us)
{
	if(!motion)
		return;
	chiaki_accel_new_zero_set_active(&motion->real_accel, x, y, z, true);
	chiaki_orientation_tracker_update(&motion->tracker,
			motion->tracker.gyro_x, motion->tracker.gyro_y, motion->tracker.gyro_z,
			x, y, z, &motion->accel_zero, false, timestamp_us);
	motion->last_timestamp_us = timestamp_us;
}

PSR_API void PSR_CALL psr_motion_gyro(psr_motion *motion, float x, float y, float z, uint32_t timestamp_us)
{
	if(!motion)
		return;
	chiaki_orientation_tracker_update(&motion->tracker, x, y, z,
			motion->tracker.accel_x, motion->tracker.accel_y, motion->tracker.accel_z,
			&motion->accel_zero, true, timestamp_us);
	motion->last_timestamp_us = timestamp_us;
}

PSR_API void PSR_CALL psr_motion_reset(psr_motion *motion)
{
	if(!motion)
		return;
	float gx = motion->tracker.gyro_x, gy = motion->tracker.gyro_y, gz = motion->tracker.gyro_z;
	chiaki_accel_new_zero_set_active(&motion->accel_zero,
			motion->real_accel.accel_x, motion->real_accel.accel_y, motion->real_accel.accel_z, false);
	chiaki_orientation_tracker_init(&motion->tracker);
	chiaki_orientation_tracker_update(&motion->tracker, gx, gy, gz,
			motion->real_accel.accel_x, motion->real_accel.accel_y, motion->real_accel.accel_z,
			&motion->accel_zero, false, motion->last_timestamp_us);
}

PSR_API void PSR_CALL psr_motion_apply(psr_motion *motion, psr_controller_state *state)
{
	if(!motion || !state)
		return;
	ChiakiControllerState chiaki_state;
	chiaki_controller_state_set_idle(&chiaki_state);
	chiaki_orientation_tracker_apply_to_controller_state(&motion->tracker, &chiaki_state);
	state->gyro_x = chiaki_state.gyro_x;
	state->gyro_y = chiaki_state.gyro_y;
	state->gyro_z = chiaki_state.gyro_z;
	state->accel_x = chiaki_state.accel_x;
	state->accel_y = chiaki_state.accel_y;
	state->accel_z = chiaki_state.accel_z;
	state->orient_x = chiaki_state.orient_x;
	state->orient_y = chiaki_state.orient_y;
	state->orient_z = chiaki_state.orient_z;
	state->orient_w = chiaki_state.orient_w;
}

/* ---------------------------------------------------------------------- PSN */

PSR_API int PSR_CALL psr_psn_generate_duid(char *out, size_t out_size)
{
	if(!out || out_size < CHIAKI_DUID_STR_SIZE)
		return CHIAKI_ERR_BUF_TOO_SMALL;
	size_t size = out_size;
	return (int)chiaki_holepunch_generate_client_device_uid(out, &size);
}

PSR_API int PSR_CALL psr_psn_list_devices(const char *psn_token, int ps5, psr_psn_device *out, size_t max_count, size_t *count)
{
	if(count)
		*count = 0;
	if(!psn_token || !*psn_token)
		return CHIAKI_ERR_INVALID_DATA;

	ChiakiHolepunchDeviceInfo *devices = NULL;
	size_t device_count = 0;
	ChiakiErrorCode err = chiaki_holepunch_list_devices(psn_token,
			ps5 ? CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5 : CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS4,
			&devices, &device_count, &g_log);
	if(err != CHIAKI_ERR_SUCCESS)
		return (int)err;

	size_t n = device_count < max_count ? device_count : max_count;
	for(size_t i = 0; out && i < n; i++)
	{
		memset(&out[i], 0, sizeof(out[i]));
		out[i].is_ps5 = devices[i].type == CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5 ? 1 : 0;
		out[i].remoteplay_enabled = devices[i].remoteplay_enabled ? 1 : 0;
		/* device_name is not guaranteed to be zero terminated. */
		size_t name_len = strnlen(devices[i].device_name, sizeof(devices[i].device_name));
		if(name_len >= sizeof(out[i].name))
			name_len = sizeof(out[i].name) - 1;
		memcpy(out[i].name, devices[i].device_name, name_len);
		memcpy(out[i].uid, devices[i].device_uid, sizeof(out[i].uid));
	}
	if(count)
		*count = out ? n : device_count;
	if(devices)
		chiaki_holepunch_free_device_list(&devices);
	return CHIAKI_ERR_SUCCESS;
}
