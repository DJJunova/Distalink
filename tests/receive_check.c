// Checks of the receive path of the protocol library, in the two places Distalink
// changes for high bitrates (patches/chiaki-ng/0002-receive-path-for-high-bitrates.patch):
//
//   1. the frame processor assembles a picture made of more than 512 units, up to
//      what the packet header can describe, and still repairs an ordinary picture;
//   2. the transport socket really gets its large receive buffer, and such a
//      buffer keeps what the former one loses while the reading thread is late.
//
// Built with GCC against the protocol library itself, not part of the product:
//
//   .\scripts\build-core.ps1 -Check
//
// Exit code 0 when every check passes. Nothing leaves this computer: the sockets
// only talk to 127.0.0.1.
#include <chiaki/common.h>
#include <chiaki/fec.h>
#include <chiaki/frameprocessor.h>
#include <chiaki/log.h>
#include <chiaki/takion.h>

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

// ---------------------------------------------------------------- log capture

static char buffer_line[256];
static int errors_logged = 0;
static bool quiet = false;

static void log_cb(ChiakiLogLevel level, const char *msg, void *user)
{
	(void)user;
	if(strstr(msg, "socket receive buffer"))
		snprintf(buffer_line, sizeof(buffer_line), "%s", msg);
	if(level == CHIAKI_LOG_ERROR)
		errors_logged++;
	if(!quiet && (level == CHIAKI_LOG_ERROR || level == CHIAKI_LOG_WARNING))
		printf("      [lib %c] %s\n", chiaki_log_level_char(level), msg);
}

// ---------------------------------------------------------------- pictures

#define UNIT_PAYLOAD 1400
#define UNIT_SIZE (UNIT_PAYLOAD + 2) // two bytes of padding count come first

static uint8_t pattern(size_t unit, size_t offset)
{
	return (uint8_t)((unit * 131u + offset * 7u + 3u) & 0xff);
}

static void fill_unit(uint8_t *unit_buf, size_t unit)
{
	unit_buf[0] = 0;
	unit_buf[1] = 0;
	for(size_t i = 0; i < UNIT_PAYLOAD; i++)
		unit_buf[2 + i] = pattern(unit, i);
}

static bool picture_matches(const uint8_t *frame, size_t frame_size, size_t source_units)
{
	if(frame_size != source_units * UNIT_PAYLOAD)
		return false;
	for(size_t unit = 0; unit < source_units; unit++)
	{
		for(size_t i = 0; i < UNIT_PAYLOAD; i += 97)
		{
			if(frame[unit * UNIT_PAYLOAD + i] != pattern(unit, i))
				return false;
		}
	}
	return true;
}

/// Feeds one picture of `source` + `fec` units to a frame processor, leaving out
/// the source units listed in `missing`, and returns what flushing gives.
static ChiakiFrameProcessorFlushResult run_picture(ChiakiLog *log, unsigned source, unsigned fec, const unsigned *missing, size_t missing_count,
		bool with_parity, bool *alloc_ok, bool *content_ok)
{
	const unsigned total = source + fec;
	// Units side by side: it is where the library's encoder writes the correction
	// units (the frame processor keeps its own, aligned copy of each unit).
	const size_t stride = UNIT_SIZE;
	uint8_t *units = calloc(total ? total : 1, stride);
	*alloc_ok = false;
	*content_ok = false;
	if(!units)
		return CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FAILED;
	for(unsigned i = 0; i < source; i++)
		fill_unit(units + i * stride, i);
	if(with_parity && fec)
	{
		if(chiaki_fec_encode(units, UNIT_SIZE, stride, source, fec) != CHIAKI_ERR_SUCCESS)
		{
			free(units);
			return CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FAILED;
		}
	}

	ChiakiFrameProcessor processor;
	chiaki_frame_processor_init(&processor, log);
	ChiakiFrameProcessorFlushResult result = CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FAILED;
	bool first = true;
	for(unsigned i = 0; i < total; i++)
	{
		bool skip = false;
		for(size_t m = 0; m < missing_count; m++)
			skip = skip || missing[m] == i;
		if(skip || (i >= source && !with_parity))
			continue;
		ChiakiTakionAVPacket packet;
		memset(&packet, 0, sizeof(packet));
		packet.is_video = true;
		packet.frame_index = 1;
		packet.packet_index = (ChiakiSeqNum16)i;
		packet.unit_index = (ChiakiSeqNum16)i;
		packet.units_in_frame_total = (uint16_t)total;
		packet.units_in_frame_fec = (uint16_t)fec;
		packet.data = units + i * stride;
		packet.data_size = UNIT_SIZE;
		if(first)
		{
			first = false;
			if(chiaki_frame_processor_alloc_frame(&processor, &packet) != CHIAKI_ERR_SUCCESS)
				goto done;
			*alloc_ok = true;
		}
		if(chiaki_frame_processor_put_unit(&processor, &packet) != CHIAKI_ERR_SUCCESS)
			goto done;
	}
	if(*alloc_ok)
	{
		uint8_t *frame = NULL;
		size_t frame_size = 0;
		result = chiaki_frame_processor_flush(&processor, &frame, &frame_size);
		*content_ok = frame && picture_matches(frame, frame_size, source);
	}
done:
	chiaki_frame_processor_fini(&processor);
	free(units);
	return result;
}

static void check_pictures(ChiakiLog *log)
{
	bool alloc_ok, content_ok;
	ChiakiFrameProcessorFlushResult result;

	printf("-- pictures made of many units\n");

	// 1300 + 200 units: about 1.8 MB, a key picture of a 100 Mbit/s stream. Refused as a whole with the former limit of 512.
	result = run_picture(log, 1300, 200, NULL, 0, false, &alloc_ok, &content_ok);
	check(alloc_ok && result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_SUCCESS && content_ok, "a picture of 1300 + 200 units (1.8 MB) is assembled, bytes intact");

	// The largest picture the packet header can describe, with and without error correction units.
	result = run_picture(log, 2048 - 1023, 1023, NULL, 0, false, &alloc_ok, &content_ok);
	check(alloc_ok && result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_SUCCESS && content_ok, "the largest picture with the most correction units (1025 + 1023)");
	result = run_picture(log, 2048, 0, NULL, 0, false, &alloc_ok, &content_ok);
	check(alloc_ok && result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_SUCCESS && content_ok, "the largest picture without correction units (2048 + 0)");

	// An ordinary picture that lost units is still repaired exactly as before.
	const unsigned lost_few[] = { 0, 7, 8, 9, 31, 64, 99 };
	result = run_picture(log, 100, 20, lost_few, sizeof(lost_few) / sizeof(lost_few[0]), true, &alloc_ok, &content_ok);
	check(alloc_ok && result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FEC_SUCCESS && content_ok, "an ordinary picture (100 + 20) that lost 7 units is repaired, bytes intact");

	// A large picture that lost a unit cannot be repaired by this error correction (it works on 256 units at most):
	// it must be reported as lost, cleanly, so that the caller asks for a new key picture.
	const unsigned lost_one[] = { 5 };
	quiet = true;
	result = run_picture(log, 1300, 200, lost_one, 1, false, &alloc_ok, &content_ok);
	quiet = false;
	check(alloc_ok && result == CHIAKI_FRAME_PROCESSOR_FLUSH_RESULT_FEC_FAILED, "a large picture that lost a unit is reported lost, without a crash");
}

// ---------------------------------------------------------------- sockets

static void takion_cb(ChiakiTakionEvent *event, void *user)
{
	(void)event;
	(void)user;
}

static SOCKET udp_socket_on_loopback(int receive_buffer, struct sockaddr_in *bound)
{
	SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if(sock == INVALID_SOCKET)
		return sock;
	if(receive_buffer > 0)
		setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (const char *)&receive_buffer, sizeof(receive_buffer));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	int len = sizeof(addr);
	if(bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0 || getsockname(sock, (struct sockaddr *)&addr, &len) != 0)
	{
		closesocket(sock);
		return INVALID_SOCKET;
	}
	if(bound)
		*bound = addr;
	return sock;
}

static double now_ms(void)
{
	static LARGE_INTEGER frequency;
	LARGE_INTEGER counter;
	if(!frequency.QuadPart)
		QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&counter);
	return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}

/// Sends a stream of `mbit` Mbit/s to a socket whose owner does not read for
/// `stall_ms`, then counts what the socket kept. Returns the share lost, 0..1.
static double lost_while_stalled(int receive_buffer, double mbit, double stall_ms, int *sent_out, int *kept_out)
{
	struct sockaddr_in to;
	SOCKET receiver = udp_socket_on_loopback(receive_buffer, &to);
	SOCKET sender = udp_socket_on_loopback(0, NULL);
	if(receiver == INVALID_SOCKET || sender == INVALID_SOCKET)
		return -1.0;

	char datagram[UNIT_SIZE + 32]; // a unit and the transport's own header
	memset(datagram, 0x5a, sizeof(datagram));
	const double interval_ms = (double)sizeof(datagram) * 8.0 / (mbit * 1000.0); // per datagram
	const double start = now_ms();
	int sent = 0;
	while(true)
	{
		const double due = start + sent * interval_ms;
		if(due - start >= stall_ms)
			break;
		while(now_ms() < due)
		{
			// spin: a sleep would be far coarser than the pace of the packets
		}
		if(sendto(sender, datagram, sizeof(datagram), 0, (struct sockaddr *)&to, sizeof(to)) == (int)sizeof(datagram))
			sent++;
	}
	Sleep(20); // let the last ones arrive

	u_long nonblocking = 1;
	ioctlsocket(receiver, FIONBIO, &nonblocking);
	int kept = 0;
	char scratch[2048];
	while(recv(receiver, scratch, sizeof(scratch), 0) > 0)
		kept++;
	closesocket(receiver);
	closesocket(sender);
	if(sent_out)
		*sent_out = sent;
	if(kept_out)
		*kept_out = kept;
	return sent > 0 ? 1.0 - (double)kept / (double)sent : 0.0;
}

static void check_sockets(ChiakiLog *log)
{
	printf("-- the transport socket's receive buffer\n");

	// A socket nobody answers on: the connection will not succeed, but the
	// socket is created and set up first, which is what is looked at here.
	struct sockaddr_in sink_addr;
	SOCKET sink = udp_socket_on_loopback(0, &sink_addr);
	check(sink != INVALID_SOCKET, "a local socket to connect to");
	if(sink == INVALID_SOCKET)
		return;

	static ChiakiTakion takion;
	ChiakiTakionConnectInfo info;
	memset(&info, 0, sizeof(info));
	info.log = log;
	info.sa = (struct sockaddr *)&sink_addr;
	info.sa_len = sizeof(sink_addr);
	info.ip_dontfrag = false;
	info.cb = takion_cb;
	info.enable_crypt = false;
	info.protocol_version = 12;
	info.close_socket = true;

	int granted = 0;
	buffer_line[0] = '\0';
	quiet = true; // the handshake nobody answers is expected to fail
	const ChiakiErrorCode err = chiaki_takion_connect(&takion, &info, NULL);
	if(err == CHIAKI_ERR_SUCCESS)
	{
		int size = sizeof(granted);
		getsockopt(takion.sock, SOL_SOCKET, SO_RCVBUF, (char *)&granted, &size);
		chiaki_takion_close(&takion);
	}
	quiet = false;
	closesocket(sink);
	check(err == CHIAKI_ERR_SUCCESS, "the transport creates and sets up its socket");
	printf("      %s\n", buffer_line[0] ? buffer_line : "(no line about the receive buffer in the library's log)");
	check(granted >= 2 * 1024 * 1024, "that socket has a receive buffer of 2 MiB or more");
	check(buffer_line[0] != '\0', "the library reports the size in its log");

	// What the size changes: the reading thread is late for a while (it also
	// assembles and decodes the pictures), packets keep coming.
	const int former = 0x19000; // the size used so far
	const double rates[] = { 15.0, 30.0, 100.0 };
	const double stalls[] = { 5.0, 10.0, 20.0, 50.0, 100.0 };
	printf("-- packets lost while the reader is late (loopback, %d byte datagrams)\n", UNIT_SIZE + 32);
	printf("      %-10s %-9s %-22s %-22s\n", "stream", "late for", "buffer of 102400 bytes", "buffer as now");
	bool large_never_loses = true;
	bool small_loses_at_100 = false;
	for(size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); r++)
	{
		for(size_t s = 0; s < sizeof(stalls) / sizeof(stalls[0]); s++)
		{
			int sent_small = 0, kept_small = 0, sent_large = 0, kept_large = 0;
			const double lost_small = lost_while_stalled(former, rates[r], stalls[s], &sent_small, &kept_small);
			const double lost_large = lost_while_stalled(granted, rates[r], stalls[s], &sent_large, &kept_large);
			printf("      %3.0f Mbit/s %4.0f ms   %4d of %4d lost (%2.0f%%) %4d of %4d lost (%2.0f%%)\n", rates[r], stalls[s],
					sent_small - kept_small, sent_small, lost_small * 100.0, sent_large - kept_large, sent_large, lost_large * 100.0);
			if(lost_large > 0.0)
				large_never_loses = false;
			if(rates[r] == 100.0 && stalls[s] >= 20.0 && lost_small > 0.0)
				small_loses_at_100 = true;
		}
	}
	check(small_loses_at_100, "the former buffer loses packets of a 100 Mbit/s stream when the reader is 20 ms late");
	check(large_never_loses, "the buffer as now loses none in any of these cases");
}

int main(void)
{
	if(chiaki_lib_init() != CHIAKI_ERR_SUCCESS)
	{
		printf("FAIL  the protocol library does not start\n");
		return 2;
	}
	ChiakiLog log;
	chiaki_log_init(&log, CHIAKI_LOG_ALL & ~(CHIAKI_LOG_VERBOSE | CHIAKI_LOG_DEBUG), log_cb, NULL);

	check_pictures(&log);
	check_sockets(&log);

	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "ALL PASSED", failures);
	return failures ? 1 : 0;
}
