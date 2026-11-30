// Measures the receive path of the protocol library the way a stream exercises
// it: a pretend console on 127.0.0.1 completes the transport's handshake, then
// sends authenticated, encrypted video packets, picture after picture, to the
// library's own receiving thread. For each picture the program notes when its
// first packet left and when the library handed the assembled picture over.
//
//   .\scripts\build-core.ps1 -Bench
//
// It prints, for a few bitrates: how long a picture takes to come out of the
// socket and be put together, and how much processor time the receiving thread
// spends per packet. It also checks that every picture arrives intact and that
// the authentication code the library computes is the one a plain, independent
// computation gives (PASS / FAIL lines; exit code 0 when all pass).
//
// Nothing leaves this computer: the sockets only talk to 127.0.0.1.
#include <chiaki/common.h>
#include <chiaki/fec.h>
#include <chiaki/frameprocessor.h>
#include <chiaki/gkcrypt.h>
#include <chiaki/log.h>
#include <chiaki/session.h>
#include <chiaki/takion.h>

#include <openssl/evp.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(bool ok, const char *what)
{
	printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
	if(!ok)
		failures++;
	fflush(stdout);
}

static int64_t now_us(void)
{
	static LARGE_INTEGER frequency;
	LARGE_INTEGER counter;
	if(!frequency.QuadPart)
		QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&counter);
	return (int64_t)(counter.QuadPart / frequency.QuadPart) * 1000000 + (int64_t)(counter.QuadPart % frequency.QuadPart) * 1000000 / frequency.QuadPart;
}

static int warnings_logged = 0;

static void log_cb(ChiakiLogLevel level, const char *msg, void *user)
{
	(void)user;
	if(level == CHIAKI_LOG_ERROR || level == CHIAKI_LOG_WARNING)
	{
		if(warnings_logged++ < 12)
			printf("      [lib %c] %s\n", chiaki_log_level_char(level), msg);
	}
}

// ------------------------------------------------------------ the two ends

#define VIDEO_HEADER_SIZE 0x15 // type byte, the transport's video header, up to the unit
#define UNIT_PAYLOAD 1400
#define UNIT_SIZE (UNIT_PAYLOAD + 2) // two bytes of padding count come first
#define PACKET_SIZE (VIDEO_HEADER_SIZE + UNIT_SIZE)
#define MAX_PICTURES 4096

static const uint8_t handshake_key[CHIAKI_HANDSHAKE_KEY_SIZE] = { 0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe, 1, 2, 3, 4, 5, 6, 7, 8 };
static const uint8_t ecdh_secret[CHIAKI_ECDH_SECRET_SIZE] = { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 11, 22, 33, 44, 55, 66,
	77, 88, 99, 110, 121, 132, 143, 154, 165, 176, 187, 198, 209, 220, 231, 242 };

typedef struct
{
	ChiakiTakion takion;
	ChiakiGKCrypt *crypt; // the receiving side's
	HANDLE connected;
	ChiakiFrameProcessor processor;
	int current_picture; // picture being assembled, -1 before the first
	bool current_done;
	unsigned source_units;
	/// The reader is busy this long when a picture begins, as it is in the
	/// application while it hands the previous picture to the decoder.
	int busy_us;
	int64_t done_us[MAX_PICTURES];
	bool intact[MAX_PICTURES];
	volatile LONG pictures_done;
	volatile LONG packets_seen;
} Receiver;

static uint8_t pattern(unsigned picture, unsigned unit, unsigned offset)
{
	return (uint8_t)((picture * 29u + unit * 131u + offset * 7u + 3u) & 0xff);
}

static bool picture_intact(const uint8_t *frame, size_t frame_size, unsigned picture, unsigned source_units)
{
	if(frame_size != (size_t)source_units * UNIT_PAYLOAD)
		return false;
	for(unsigned unit = 0; unit < source_units; unit++)
	{
		for(unsigned i = 0; i < UNIT_PAYLOAD; i += 89)
		{
			if(frame[(size_t)unit * UNIT_PAYLOAD + i] != pattern(picture, unit, i))
				return false;
		}
	}
	return true;
}

/// What the library's stream connection does with a video packet: decrypt it,
/// put it in the picture, hand the picture over as soon as it is complete.
static void receiver_cb(ChiakiTakionEvent *event, void *user)
{
	Receiver *receiver = user;
	if(event->type == CHIAKI_TAKION_EVENT_TYPE_CONNECTED)
	{
		SetEvent(receiver->connected);
		return;
	}
	if(event->type != CHIAKI_TAKION_EVENT_TYPE_AV || !event->av->is_video)
		return;
	ChiakiTakionAVPacket *packet = event->av;
	InterlockedIncrement(&receiver->packets_seen);
	chiaki_gkcrypt_decrypt(receiver->crypt, packet->key_pos + CHIAKI_GKCRYPT_BLOCK_SIZE, packet->data, packet->data_size);

	const int picture = packet->frame_index;
	if(picture != receiver->current_picture)
	{
		receiver->current_picture = picture;
		receiver->current_done = false;
		if(chiaki_frame_processor_alloc_frame(&receiver->processor, packet) != CHIAKI_ERR_SUCCESS)
			return;
		if(receiver->busy_us > 0)
		{
			const int64_t until = now_us() + receiver->busy_us;
			while(now_us() < until)
				YieldProcessor();
		}
	}
	chiaki_frame_processor_put_unit(&receiver->processor, packet);
	if(receiver->current_done)
		return;
	if(chiaki_frame_processor_flush_possible(&receiver->processor) || packet->unit_index == packet->units_in_frame_total - 1)
	{
		uint8_t *frame = NULL;
		size_t frame_size = 0;
		const ChiakiFrameProcessorFlushResult result = chiaki_frame_processor_flush(&receiver->processor, &frame, &frame_size);
		receiver->current_done = true;
		if(picture >= 0 && picture < MAX_PICTURES)
		{
			receiver->done_us[picture] = now_us();
			// (repaired by the error correction units counts: the bytes are what matters)
			receiver->intact[picture] = (result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_SUCCESS
							|| result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FEC_SUCCESS)
					&& picture_intact(frame, frame_size, (unsigned)picture, receiver->source_units);
		}
		InterlockedIncrement(&receiver->pictures_done);
	}
}

static void put_be16(uint8_t *at, uint16_t value)
{
	at[0] = (uint8_t)(value >> 8);
	at[1] = (uint8_t)value;
}

static void put_be32(uint8_t *at, uint32_t value)
{
	at[0] = (uint8_t)(value >> 24);
	at[1] = (uint8_t)(value >> 16);
	at[2] = (uint8_t)(value >> 8);
	at[3] = (uint8_t)value;
}

static uint32_t get_be32(const uint8_t *at)
{
	return ((uint32_t)at[0] << 24) | ((uint32_t)at[1] << 16) | ((uint32_t)at[2] << 8) | at[3];
}

/// The console's part of the handshake: INIT -> INIT_ACK, COOKIE -> COOKIE_ACK.
static bool answer_handshake(SOCKET console, struct sockaddr_in *client)
{
	uint8_t buf[256];
	int client_len = sizeof(*client);
	DWORD timeout = 3000;
	setsockopt(console, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));

	int received = recvfrom(console, (char *)buf, sizeof(buf), 0, (struct sockaddr *)client, &client_len);
	if(received < 1 + 0x10 + 0x10 || buf[0] != 0 || buf[1 + 0xc] != 1 /* INIT */)
		return false;
	const uint32_t client_tag = get_be32(buf + 1 + 0x10);

	uint8_t ack[1 + 0x10 + 0x10 + 0x20];
	memset(ack, 0, sizeof(ack));
	put_be32(ack + 1, client_tag);
	ack[1 + 0xc] = 2; // INIT_ACK
	put_be16(ack + 1 + 0xe, (uint16_t)(0x10 + 0x20 + 4));
	uint8_t *payload = ack + 1 + 0x10;
	put_be32(payload, 0x51a7e000u); // the console's tag
	put_be32(payload + 4, 0x19000);
	put_be16(payload + 8, 0x64);
	put_be16(payload + 0xa, 0x64);
	put_be32(payload + 0xc, 0x51a7e000u);
	if(sendto(console, (const char *)ack, sizeof(ack), 0, (struct sockaddr *)client, client_len) != (int)sizeof(ack))
		return false;

	received = recvfrom(console, (char *)buf, sizeof(buf), 0, (struct sockaddr *)client, &client_len);
	if(received < 1 + 0x10 || buf[1 + 0xc] != 0xa /* COOKIE */)
		return false;
	uint8_t cookie_ack[1 + 0x10];
	memset(cookie_ack, 0, sizeof(cookie_ack));
	put_be32(cookie_ack + 1, client_tag);
	cookie_ack[1 + 0xc] = 0xb; // COOKIE_ACK
	put_be16(cookie_ack + 1 + 0xe, 4);
	return sendto(console, (const char *)cookie_ack, sizeof(cookie_ack), 0, (struct sockaddr *)client, client_len) == (int)sizeof(cookie_ack);
}

/// The units of one picture as the console holds them before sending: the
/// source units, then the error correction units computed from them.
static bool build_units(uint8_t *units, unsigned picture, unsigned source_units, unsigned fec_units)
{
	for(unsigned unit = 0; unit < source_units; unit++)
	{
		uint8_t *data = units + (size_t)unit * UNIT_SIZE;
		data[0] = 0;
		data[1] = 0;
		for(unsigned i = 0; i < UNIT_PAYLOAD; i++)
			data[2 + i] = pattern(picture, unit, i);
	}
	// (units side by side: it is where the library's encoder writes the correction units)
	return chiaki_fec_encode(units, UNIT_SIZE, UNIT_SIZE, source_units, fec_units) == CHIAKI_ERR_SUCCESS;
}

/// One video packet as the console would send it: header, encrypted unit, authentication code.
static void build_packet(uint8_t *buf, ChiakiGKCrypt *crypt, unsigned picture, unsigned unit, unsigned source_units, unsigned fec_units,
		uint16_t packet_index, uint64_t key_pos, const uint8_t *plain_unit)
{
	memset(buf, 0, VIDEO_HEADER_SIZE);
	buf[0] = 2; // video
	put_be16(buf + 1, packet_index);
	put_be16(buf + 3, (uint16_t)picture);
	const unsigned total = source_units + fec_units;
	put_be32(buf + 5, ((uint32_t)unit << 21) | ((uint32_t)(total - 1) << 10) | (uint32_t)fec_units);
	put_be32(buf + 0xe, (uint32_t)key_pos);
	uint8_t *data = buf + VIDEO_HEADER_SIZE;
	memcpy(data, plain_unit, UNIT_SIZE);
	chiaki_gkcrypt_encrypt(crypt, key_pos + CHIAKI_GKCRYPT_BLOCK_SIZE, data, UNIT_SIZE);
	chiaki_takion_packet_mac(crypt, buf, PACKET_SIZE, key_pos, NULL, NULL);
}

static int compare_i64(const void *a, const void *b)
{
	const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
	return x < y ? -1 : x > y ? 1 : 0;
}

/// Processor cycles per millisecond, to turn a thread's cycle count into time
/// (the times Windows keeps per thread are sampled at its clock tick: useless
/// for work done in bursts of a few microseconds).
static double cycles_per_ms(void)
{
	static double value = 0.0;
	if(value > 0.0)
		return value;
	ULONG64 before = 0, after = 0;
	QueryThreadCycleTime(GetCurrentThread(), &before);
	const int64_t start = now_us();
	while(now_us() - start < 100000)
		YieldProcessor();
	QueryThreadCycleTime(GetCurrentThread(), &after);
	value = (double)(after - before) / ((double)(now_us() - start) / 1000.0);
	return value;
}

static double thread_cpu_ms(HANDLE thread)
{
	ULONG64 cycles = 0;
	if(!QueryThreadCycleTime(thread, &cycles))
		return 0.0;
	return (double)cycles / cycles_per_ms();
}

/// A stream of `mbit` Mbit/s at 60 pictures per second for `pictures` pictures.
/// spacing_us: time between two packets of a picture (0: back to back, as fast
/// as the sender can go; 12: what a 1 Gbit/s wire imposes).
/// busy_us: the reader is busy that long when a picture begins (see Receiver).
/// lossy: one picture out of four loses two of its source packets on the way;
/// the error correction units repair it, after the transport has waited for the
/// missing packets as long as it does (16 ms).
/// former: read the socket the way the library did before Distalink's change
/// (an event created and destroyed for every packet), to compare.
static void run_stream(ChiakiLog *log, double mbit, int pictures, int spacing_us, int busy_us, bool lossy, bool former)
{
	const unsigned source_units = (unsigned)(mbit * 1e6 / 8.0 / 60.0 / UNIT_PAYLOAD + 0.999);
	const unsigned fec_units = source_units / 10 + 1; // about what a console adds
	const unsigned per_picture = source_units + fec_units;
	char title[280];
	snprintf(title, sizeof(title), "%.0f Mbit/s, %u + %u packets per picture, %s%s%s%s", mbit, source_units, fec_units,
			spacing_us ? "spaced as on a 1 Gbit/s wire" : "back to back", busy_us ? ", reader busy 2 ms when a picture begins" : "",
			lossy ? ", two packets lost in one picture out of four" : "", former ? "  [former way of reading]" : "");
	printf("-- %s\n", title);

	SOCKET console = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	struct sockaddr_in console_addr;
	memset(&console_addr, 0, sizeof(console_addr));
	console_addr.sin_family = AF_INET;
	console_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int len = sizeof(console_addr);
	if(console == INVALID_SOCKET || bind(console, (struct sockaddr *)&console_addr, sizeof(console_addr)) != 0
			|| getsockname(console, (struct sockaddr *)&console_addr, &len) != 0)
	{
		check(false, "a local socket for the pretend console");
		return;
	}
	int send_buffer = 4 * 1024 * 1024;
	setsockopt(console, SOL_SOCKET, SO_SNDBUF, (const char *)&send_buffer, sizeof(send_buffer));

	static Receiver receiver;
	memset(&receiver, 0, sizeof(receiver));
	receiver.current_picture = -1;
	receiver.source_units = source_units;
	receiver.busy_us = busy_us;
	receiver.connected = CreateEventW(NULL, TRUE, FALSE, NULL);
	chiaki_frame_processor_init(&receiver.processor, log);
	receiver.crypt = chiaki_gkcrypt_new(log, CHIAKI_GKCRYPT_KEY_BUF_BLOCKS_DEFAULT, 3, handshake_key, ecdh_secret);
	ChiakiGKCrypt *console_crypt = chiaki_gkcrypt_new(log, 0, 3, handshake_key, ecdh_secret);
	if(!receiver.crypt || !console_crypt)
	{
		check(false, "the stream's encryption keys");
		return;
	}

	ChiakiTakionConnectInfo info;
	memset(&info, 0, sizeof(info));
	info.log = log;
	info.sa = (struct sockaddr *)&console_addr;
	info.sa_len = sizeof(console_addr);
	info.ip_dontfrag = false;
	info.cb = receiver_cb;
	info.cb_user = &receiver;
	info.enable_crypt = true;
	info.protocol_version = 12;
	info.close_socket = true;
	if(chiaki_takion_connect(&receiver.takion, &info, NULL) != CHIAKI_ERR_SUCCESS)
	{
		check(false, "the transport starts");
		return;
	}
	struct sockaddr_in client;
	const bool shaken = answer_handshake(console, &client) && WaitForSingleObject(receiver.connected, 3000) == WAIT_OBJECT_0;
	if(!shaken)
	{
		check(false, "the transport's handshake with the pretend console");
		chiaki_takion_close(&receiver.takion);
		closesocket(console);
		return;
	}
	chiaki_takion_set_crypt(&receiver.takion, NULL, receiver.crypt);
	// (the thread is waiting for its next packet: taking its event away between
	// two packets sends it back to the library's former way of reading)
	void *const kept_event = receiver.takion.recv_event;
	if(former)
		receiver.takion.recv_event = NULL;

	// Everything the console will send, prepared beforehand: only the sending is timed.
	const size_t total_packets = (size_t)pictures * per_picture;
	uint8_t *packets = malloc(total_packets * PACKET_SIZE);
	int64_t *first_sent = calloc((size_t)pictures, sizeof(int64_t));
	int64_t *last_sent = calloc((size_t)pictures, sizeof(int64_t));
	if(!packets || !first_sent || !last_sent)
	{
		check(false, "memory for the pictures");
		return;
	}
	uint64_t key_pos = 0;
	uint16_t packet_index = 0;
	uint8_t *units = malloc((size_t)per_picture * UNIT_SIZE);
	bool units_ok = units != NULL;
	for(int p = 0; p < pictures && units_ok; p++)
	{
		units_ok = build_units(units, (unsigned)p, source_units, fec_units);
		for(unsigned u = 0; u < per_picture && units_ok; u++)
		{
			build_packet(packets + ((size_t)p * per_picture + u) * PACKET_SIZE, console_crypt, (unsigned)p, u, source_units, fec_units,
					packet_index++, key_pos, units + (size_t)u * UNIT_SIZE);
			key_pos += (UNIT_SIZE + CHIAKI_GKCRYPT_BLOCK_SIZE - 1) / CHIAKI_GKCRYPT_BLOCK_SIZE * CHIAKI_GKCRYPT_BLOCK_SIZE;
		}
	}
	free(units);
	if(!units_ok)
	{
		check(false, "the pictures' error correction units");
		return;
	}

	Sleep(50); // the key stream of the receiving side gets ahead, as it does before a stream's first picture
	const double cpu_before = thread_cpu_ms(receiver.takion.thread.thread);
	const int64_t start = now_us();
	int send_failures = 0;
	size_t lost_packets = 0;
	for(int p = 0; p < pictures; p++)
	{
		const int64_t due = start + (int64_t)p * 1000000 / 60;
		while(now_us() < due)
			YieldProcessor();
		first_sent[p] = now_us();
		for(unsigned u = 0; u < per_picture; u++)
		{
			if(spacing_us)
			{
				const int64_t packet_due = first_sent[p] + (int64_t)u * spacing_us;
				while(now_us() < packet_due)
					YieldProcessor();
			}
			if(lossy && p % 4 == 1 && (u == 5 || u == source_units / 2))
			{
				lost_packets++;
				continue; // lost on the way
			}
			const uint8_t *packet = packets + ((size_t)p * per_picture + u) * PACKET_SIZE;
			if(sendto(console, (const char *)packet, PACKET_SIZE, 0, (struct sockaddr *)&client, sizeof(client)) != PACKET_SIZE)
				send_failures++;
		}
		last_sent[p] = now_us();
	}
	// Let the last picture through.
	for(int wait = 0; wait < 200 && receiver.pictures_done < pictures; wait++)
		Sleep(5);
	const double cpu_after = thread_cpu_ms(receiver.takion.thread.thread);

	int complete = 0, intact = 0;
	int64_t *whole = calloc((size_t)pictures, sizeof(int64_t));
	int64_t *behind = calloc((size_t)pictures, sizeof(int64_t));
	for(int p = 0; p < pictures; p++)
	{
		if(!receiver.done_us[p])
			continue;
		whole[complete] = receiver.done_us[p] - first_sent[p];
		// (the picture is complete once its last *source* packet is in: the time
		// the receiver is behind the sender is counted from the whole picture's
		// last packet only when that is later)
		behind[complete] = receiver.done_us[p] - last_sent[p];
		complete++;
		if(receiver.intact[p])
			intact++;
	}
	qsort(whole, (size_t)complete, sizeof(int64_t), compare_i64);
	qsort(behind, (size_t)complete, sizeof(int64_t), compare_i64);
	const long seen = receiver.packets_seen;
	if(complete > 0)
	{
		printf("      first packet sent -> picture assembled: median %.2f ms, 95%% %.2f ms, worst %.2f ms\n", whole[complete / 2] / 1000.0,
				whole[(size_t)complete * 95 / 100] / 1000.0, whole[complete - 1] / 1000.0);
		printf("      last packet sent  -> picture assembled: median %+.2f ms, 95%% %+.2f ms, worst %+.2f ms\n", behind[complete / 2] / 1000.0,
				behind[(size_t)complete * 95 / 100] / 1000.0, behind[complete - 1] / 1000.0);
	}
	if(seen > 0)
	{
		// (the time the reader is made busy is not the library's)
		const double busy_ms = (double)busy_us / 1000.0 * (double)complete;
		const double cpu_ms = cpu_after - cpu_before - busy_ms;
		printf("      receiving thread: %.2f microseconds of processor per packet (%.1f %% of one core at this bitrate)\n",
				cpu_ms * 1000.0 / (double)seen, cpu_ms / ((double)pictures * 1000.0 / 60.0) * 100.0);
	}
	char line[200];
	snprintf(line, sizeof(line), "every picture assembled, bytes intact (%d of %d, %ld of %zu packets seen)", intact, pictures, seen,
			total_packets - lost_packets);
	check(send_failures == 0 && complete == pictures && intact == pictures, line);

	receiver.takion.recv_event = kept_event;
	chiaki_takion_close(&receiver.takion);
	chiaki_frame_processor_fini(&receiver.processor);
	chiaki_gkcrypt_free(receiver.crypt);
	chiaki_gkcrypt_free(console_crypt);
	CloseHandle(receiver.connected);
	closesocket(console);
	free(packets);
	free(first_sent);
	free(last_sent);
	free(whole);
	free(behind);
}

// ------------------------------------------------------------ authentication code

/// The authentication code computed the plain way, from nothing each time: what
/// the library's own computation must agree with whatever it keeps between calls.
static bool reference_gmac(const uint8_t *key, const uint8_t *iv, const uint8_t *buf, size_t size, uint8_t *out)
{
	bool ok = false;
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	int len = 0;
	if(ctx && EVP_CipherInit_ex(ctx, EVP_aes_128_gcm(), NULL, NULL, NULL, 1)
			&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, CHIAKI_GKCRYPT_BLOCK_SIZE, NULL) && EVP_CipherInit_ex(ctx, NULL, NULL, key, iv, 1)
			&& EVP_EncryptUpdate(ctx, NULL, &len, buf, (int)size) && EVP_EncryptFinal_ex(ctx, NULL, &len)
			&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, CHIAKI_GKCRYPT_GMAC_SIZE, out))
		ok = true;
	EVP_CIPHER_CTX_free(ctx);
	return ok;
}

static void counter_add(uint8_t *out, const uint8_t *base, uint64_t v)
{
	size_t i = 0;
	do
	{
		uint64_t r = base[i] + v;
		out[i] = (uint8_t)(r & 0xff);
		v = r >> 8;
		i++;
	} while(i < CHIAKI_GKCRYPT_BLOCK_SIZE && v);
	if(i < CHIAKI_GKCRYPT_BLOCK_SIZE)
		memcpy(out + i, base + i, CHIAKI_GKCRYPT_BLOCK_SIZE - i);
}

static uint32_t xorshift(uint32_t *state)
{
	uint32_t x = *state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return *state = x;
}

static void check_gmac(ChiakiLog *log)
{
	printf("-- the authentication code of a packet\n");
	ChiakiGKCrypt *crypt = chiaki_gkcrypt_new(log, 0, 3, handshake_key, ecdh_secret);
	if(!crypt)
	{
		check(false, "the keys");
		return;
	}
	uint32_t seed = 0x2545f491u;
	uint8_t buf[1500];
	int mismatches = 0, cases = 0;
	uint64_t key_pos = 0;
	for(int i = 0; i < 200000; i++)
	{
		const size_t size = 16 + xorshift(&seed) % (sizeof(buf) - 16);
		for(size_t k = 0; k < size; k += 4)
		{
			const uint32_t r = xorshift(&seed);
			memcpy(buf + k, &r, k + 4 <= size ? 4 : size - k);
		}
		// Mostly forward by about a packet, as in a stream (the key changes every
		// 45000 bytes); now and then far ahead, and now and then back to an earlier
		// position, as a packet that arrives late does.
		const uint32_t jump = xorshift(&seed) % 100;
		uint64_t pos = key_pos;
		if(jump < 90)
			key_pos = pos = key_pos + 1408;
		else if(jump < 95)
			key_pos = pos = key_pos + 45000 * (1 + xorshift(&seed) % 5);
		else
			pos = key_pos > 200000 ? key_pos - xorshift(&seed) % 200000 : 0;

		uint8_t got[CHIAKI_GKCRYPT_GMAC_SIZE] = { 0 }, want[CHIAKI_GKCRYPT_GMAC_SIZE] = { 0 };
		const ChiakiErrorCode err = chiaki_gkcrypt_gmac(crypt, pos, buf, size, got);

		uint8_t iv[CHIAKI_GKCRYPT_BLOCK_SIZE], key[CHIAKI_GKCRYPT_BLOCK_SIZE];
		counter_add(iv, crypt->iv, pos / 0x10);
		const uint64_t key_index = (pos > 0 ? pos - 1 : 0) / CHIAKI_GKCRYPT_GMAC_KEY_REFRESH_KEY_POS;
		chiaki_gkcrypt_gen_tmp_gmac_key(crypt, key_index, key);
		cases++;
		if(err != CHIAKI_ERR_SUCCESS || !reference_gmac(key, iv, buf, size, want) || memcmp(got, want, sizeof(got)) != 0)
			mismatches++;
	}
	char line[160];
	snprintf(line, sizeof(line), "the library's code equals an independent computation in %d cases out of %d", cases - mismatches, cases);
	check(mismatches == 0, line);

	// And what it costs.
	const int rounds = 300000;
	memset(buf, 0x3c, sizeof(buf));
	uint8_t mac[CHIAKI_GKCRYPT_GMAC_SIZE];
	const int64_t start = now_us();
	for(int i = 0; i < rounds; i++)
		chiaki_gkcrypt_gmac(crypt, key_pos + (uint64_t)i * 1408, buf, PACKET_SIZE, mac);
	const int64_t elapsed = now_us() - start;
	printf("      one authentication code over a %d byte packet: %.2f microseconds\n", PACKET_SIZE, (double)elapsed / rounds);
	chiaki_gkcrypt_free(crypt);
}

int main(int argc, char **argv)
{
	if(chiaki_lib_init() != CHIAKI_ERR_SUCCESS)
	{
		printf("FAIL  the protocol library does not start\n");
		return 2;
	}
	ChiakiLog log;
	chiaki_log_init(&log, CHIAKI_LOG_ALL & ~(CHIAKI_LOG_VERBOSE | CHIAKI_LOG_DEBUG | CHIAKI_LOG_INFO), log_cb, NULL);
	const int pictures = argc > 1 ? atoi(argv[1]) : 600;

	const int count = pictures > 0 && pictures <= MAX_PICTURES ? pictures : 600;

	check_gmac(&log);
	// Each case twice: the library's former way of reading its socket, then the present one.
	const double rates[] = { 15.0, 30.0, 100.0 };
	for(size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); r++)
	{
		run_stream(&log, rates[r], count, 12, 0, false, true);
		run_stream(&log, rates[r], count, 12, 0, false, false);
	}
	// The reader late when a picture begins: what was sent meanwhile waits in the socket.
	run_stream(&log, 100.0, count, 12, 2000, false, true);
	run_stream(&log, 100.0, count, 12, 2000, false, false);
	// Packets as fast as the sender can go.
	run_stream(&log, 100.0, count, 0, 0, false, true);
	run_stream(&log, 100.0, count, 0, 0, false, false);
	// Packets lost on the way: the transport waits for them (short, timed waits), then the picture is repaired.
	run_stream(&log, 30.0, count, 12, 0, true, true);
	run_stream(&log, 30.0, count, 12, 0, true, false);

	char line[120];
	snprintf(line, sizeof(line), "the library logged no warning or error (%d)", warnings_logged);
	check(warnings_logged == 0, line);
	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "ALL PASSED", failures);
	return failures ? 1 : 0;
}
