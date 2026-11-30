// Smoke test for distalink_core.dll, built with MSVC against the GCC-built DLL.
// Checks the ABI (structure layout, calling convention, callbacks from core
// threads) and runs a short LAN discovery, printing every console that answers.
//
//   core_smoke.exe [seconds] [v|q] [host]
#include "psr_core.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

static void PSR_CALL on_log(int level, const char *msg, void *)
{
	const char *tag = level == PSR_LOG_ERROR ? "E" : level == PSR_LOG_WARNING ? "W" : level == PSR_LOG_INFO ? "I" : "V";
	std::printf("[core %s] %s\n", tag, msg);
	std::fflush(stdout);
}

static void PSR_CALL on_hosts(const psr_host_info *hosts, size_t count, void *)
{
	std::printf("discovery: %zu host(s)\n", count);
	for(size_t i = 0; i < count; i++)
	{
		const psr_host_info &h = hosts[i];
		const char *state = h.state == PSR_HOST_STATE_READY ? "ready" : h.state == PSR_HOST_STATE_STANDBY ? "standby" : "unknown";
		std::printf("  name=\"%s\" addr=%s type=%s state=%s ps5=%d target=%d fw=%s proto=%s port=%u app=\"%s\"\n",
				h.name, h.addr, h.type, state, h.is_ps5, h.target, h.system_version, h.protocol_version,
				(unsigned)h.request_port, h.running_app_name);
	}
	std::fflush(stdout);
}

int main(int argc, char **argv)
{
	int seconds = argc > 1 ? std::atoi(argv[1]) : 4;

	std::printf("abi=%d protocol=%s\n", psr_core_abi_version(), psr_core_protocol_version());

	const uint32_t sizes[] = PSR_LAYOUT_SIZES;
	int layout = psr_core_check_layout(sizes, std::size(sizes));
	std::printf("layout check: %s (%d)\n", layout == 0 ? "OK" : "MISMATCH", layout);
	if(layout != 0)
		return 2;

	const bool verbose = argc > 2 && argv[2][0] == 'v';
	int err = psr_core_init(on_log, nullptr, verbose ? PSR_LOG_ALL : (PSR_LOG_ERROR | PSR_LOG_WARNING | PSR_LOG_INFO));
	std::printf("init: %d (%s)\n", err, psr_error_string(err));
	if(err != 0)
		return 3;

	psr_controller_state state;
	psr_controller_state_idle(&state);
	psr_motion *motion = psr_motion_create();
	psr_motion_accel(motion, 0.0f, 1.0f, 0.0f, 1000);
	psr_motion_gyro(motion, 0.0f, 0.0f, 0.0f, 2000);
	psr_motion_apply(motion, &state);
	psr_motion_destroy(motion);
	std::printf("motion: orient=(%.3f %.3f %.3f %.3f) accel=(%.2f %.2f %.2f)\n", state.orient_x, state.orient_y,
			state.orient_z, state.orient_w, state.accel_x, state.accel_y, state.accel_z);

	char duid[64] = {};
	err = psr_psn_generate_duid(duid, sizeof(duid));
	std::printf("duid: %d len=%zu\n", err, std::strlen(duid));

	// Optional third argument: discover one host directly instead of the LAN.
	psr_discovery *discovery = argc > 3 ? psr_discovery_start_host(argv[3], 500, on_hosts, nullptr)
										: psr_discovery_start_lan(500, on_hosts, nullptr);
	if(!discovery)
	{
		std::printf("discovery: failed to start\n");
		return 4;
	}
	Sleep(static_cast<DWORD>(seconds) * 1000);
	psr_discovery_stop(discovery);
	std::printf("done\n");
	return 0;
}
