# Distalink.exe -- native host: window, WebView2 interface, Direct3D 11 video
# pipeline, audio, controllers. Built with MSVC; dependencies come from vcpkg.
cmake_minimum_required(VERSION 3.24)
project(Distalink VERSION 1.0.0 LANGUAGES CXX)

if(NOT MSVC)
	message(FATAL_ERROR "Distalink.exe is built with MSVC. Use scripts/build.ps1.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(PSR_CORE_DIR "" CACHE PATH "Folder with distalink_core.dll and distalink_core.lib")
if(NOT EXISTS "${PSR_CORE_DIR}/distalink_core.lib")
	message(FATAL_ERROR "distalink_core.lib not found in PSR_CORE_DIR='${PSR_CORE_DIR}'. Build the core first.")
endif()

find_package(nlohmann_json CONFIG REQUIRED)
find_package(wil CONFIG REQUIRED)
find_package(unofficial-webview2 CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(FFMPEG REQUIRED)
# Xbox remote play: WebRTC (ICE, DTLS, SRTP, SCTP data channels) and the console's Opus sound.
find_package(LibDataChannel CONFIG REQUIRED)
find_package(Opus CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
if(TARGET LibDataChannel::LibDataChannelStatic)
	set(PSR_DATACHANNEL LibDataChannel::LibDataChannelStatic)
else()
	set(PSR_DATACHANNEL LibDataChannel::LibDataChannel)
endif()

file(GLOB_RECURSE PSR_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")

add_executable(Distalink WIN32 ${PSR_SOURCES} res/Distalink.manifest res/Distalink.rc)

# Compile Shader Model 5 bytecode with the Windows SDK when building the app.
# The generated headers are embedded in the executable, including the optional
# motion and frame generation passes. No shader compiler is needed at runtime.
get_filename_component(_psr_sdk_bin "${CMAKE_RC_COMPILER}" DIRECTORY)
find_program(PSR_FXC NAMES fxc HINTS "${_psr_sdk_bin}" "$ENV{WindowsSdkVerBinPath}/x64" REQUIRED)

function(psr_shader_group group)
	set(source "${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${group}.hlsl")
	set(outdir "${CMAKE_CURRENT_BINARY_DIR}/shaders/${group}")
	file(MAKE_DIRECTORY "${outdir}")
	set(includes "")
	foreach(entry IN LISTS ARGN)
		if(entry MATCHES "^VS")
			set(profile vs_5_0)
		elseif(entry MATCHES "^CS")
			set(profile cs_5_0)
		else()
			set(profile ps_5_0)
		endif()
		set(header "${outdir}/${entry}.h")
		add_custom_command(OUTPUT "${header}"
			COMMAND "${PSR_FXC}" /nologo /O3 /T ${profile} /E ${entry} /Vn ${entry} /Fh "${header}" "${source}"
			DEPENDS "${source}"
			COMMENT "Compiling ${group}.${entry}"
			VERBATIM)
		target_sources(Distalink PRIVATE "${header}")
		string(APPEND includes "#include \"${group}/${entry}.h\"\n")
	endforeach()
	file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/${group}.h"
		CONTENT "#pragma once\nnamespace psr::${group} {\n${includes}}\n")
endfunction()

psr_shader_group(video VSMain PSConvert PSBilinear PSNearest PSBicubic PSLanczos PSFinal
	PSLumaReduce PSLumaChange PSPeak PSAround PSAroundBlur PSClean PSShrink PSStir PSHold)
psr_shader_group(backdrop PSStill PSSoft PSShade)
psr_shader_group(framegen VSMain CSPlace CSHide PSSeen PSMatched PSJudge PSRank PSDetail PSFixed PSMerge PSCompose)
psr_shader_group(guide VSMain PSDetail PSStill PSMoving PSMask PSHoles PSFill PSMemory PSCalm PSShare PSGuide PSFinish)
psr_shader_group(motion VSMain PSLuma PSTint PSDown PSSoften PSGradient PSTensor PSBlurH PSBlurV
	PSProducts PSSolve PSProductsCubic PSSearch PSChoose PSMark PSAgree PSBorder PSMedian PSResidual PSConfidence PSSpread PSSmooth
	PSSettle PSMotion PSTrustRaw PSTrust PSGrey PSVisualize)

target_include_directories(Distalink PRIVATE
	src
	"${CMAKE_CURRENT_BINARY_DIR}"
	"${CMAKE_CURRENT_SOURCE_DIR}/../core/include"
	${FFMPEG_INCLUDE_DIRS})
target_link_directories(Distalink PRIVATE ${FFMPEG_LIBRARY_DIRS})

target_compile_definitions(Distalink PRIVATE
	UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
	_WIN32_WINNT=0x0A00
	PSR_VERSION="${PROJECT_VERSION}")

target_compile_options(Distalink PRIVATE /W4 /permissive- /utf-8 /MP /Zc:__cplusplus /EHsc
	/wd4100   # unreferenced parameter: common in COM callbacks
	/wd4324)  # padding from alignas

target_link_libraries(Distalink PRIVATE
	nlohmann_json::nlohmann_json
	WIL::WIL
	unofficial::webview2::webview2
	SDL3::SDL3
	${FFMPEG_LIBRARIES}
	${PSR_DATACHANNEL}
	Opus::opus
	ZLIB::ZLIB
	"${PSR_CORE_DIR}/distalink_core.lib"
	d3d11 dxgi dxguid dwmapi shlwapi windowscodecs wlanapi avrt winmm iphlpapi ws2_32
	ole32 oleaut32 uuid shell32 user32 gdi32 advapi32 crypt32 wintrust version propsys powrprof winhttp bcrypt
	mfplat mf mfreadwrite mfuuid strmiids cfgmgr32 delayimp)
# Windows' media libraries are only loaded when a capture card is used (and some editions of
# Windows do not have them: see MediaFoundationCapture.cpp).
target_link_options(Distalink PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mf.dll /DELAYLOAD:mfreadwrite.dll)

# NVIDIA's AI upscalers -- RTX Video Super Resolution driven directly and RTX
# Video HDR (RTX Video SDK), the experimental DLSS mode (DLSS SDK) -- live in a
# separate module, distalink_nvidia.dll (sources in ../nvidia, MIT licence), that
# Distalink.exe loads at run time from the "nvidia" folder next to it.
# Distalink.exe itself contains no NVIDIA code and is the same with or without
# the SDKs.
#
# The module is built when the SDKs are in third_party/nvidia (see
# third_party/nvidia/LISEZMOI.txt) and PSR_USE_NVIDIA_SDKS is ON. It holds
# NVIDIA's libraries, which are not free software: it is never part of the AGPL
# installer, and scripts/build.ps1 -NoNvidia leaves it out even when the SDKs are
# there. It is distributed on its own, under its own terms (nvidia/LICENSE.txt).
target_include_directories(Distalink PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/include")

option(PSR_USE_NVIDIA_SDKS "Build the NVIDIA module from the SDKs found in third_party/nvidia" ON)
set(PSR_RTX_VIDEO_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/nvidia/RTXVideoSDK" CACHE PATH "NVIDIA RTX Video SDK folder (optional)")
set(PSR_DLSS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/nvidia/DLSS" CACHE PATH "NVIDIA DLSS SDK folder (optional)")
set(_psr_have_rtx_video OFF)
set(_psr_have_dlss OFF)
if(NOT PSR_USE_NVIDIA_SDKS)
	message(STATUS "NVIDIA module: not built (PSR_USE_NVIDIA_SDKS=OFF)")
endif()
if(PSR_USE_NVIDIA_SDKS AND EXISTS "${PSR_RTX_VIDEO_SDK_DIR}/include/nvsdk_ngx_helpers_vsr.h" AND EXISTS "${PSR_RTX_VIDEO_SDK_DIR}/lib/Windows/x64/nvsdk_ngx_d.lib")
	set(_psr_have_rtx_video ON)
endif()
if(PSR_USE_NVIDIA_SDKS AND EXISTS "${PSR_DLSS_SDK_DIR}/include/nvsdk_ngx_helpers.h" AND EXISTS "${PSR_DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
	set(_psr_have_dlss ON)
endif()

if(_psr_have_dlss OR _psr_have_rtx_video)
	# The module and NVIDIA's feature libraries go to their own folder, as they
	# are installed: <program folder>/nvidia.
	set(_psr_nvidia_out "${CMAKE_CURRENT_BINARY_DIR}/nvidia")
	add_library(distalink_nvidia SHARED
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/NvidiaModule.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/FrameGen.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/FrameGen.h"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/NeuralRendering.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/NeuralRendering.h"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/Reflex.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/src/Reflex.h")
	set_target_properties(distalink_nvidia PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${_psr_nvidia_out}"
		PDB_OUTPUT_DIRECTORY "${_psr_nvidia_out}")
	target_include_directories(distalink_nvidia PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../nvidia/include")
	target_compile_definitions(distalink_nvidia PRIVATE
		UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
		_WIN32_WINNT=0x0A00
		PSR_VERSION="${PROJECT_VERSION}")
	target_compile_options(distalink_nvidia PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc
		/wd4100   # unreferenced parameter
		$<$<CONFIG:Release,RelWithDebInfo>:/Zi /O2 /Gy>)
	target_link_options(distalink_nvidia PRIVATE $<$<CONFIG:Release,RelWithDebInfo>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)

	# One NGX core library serves both features; the DLSS SDK carries the more
	# recent one. "_d": built for the dynamic C runtime, like the rest of the
	# application. The libraries are copied into the build folder first: the
	# linker reads its argument file in the system code page and trips over
	# accented folder names.
	if(_psr_have_dlss)
		set(_psr_ngx_lib_dir "${PSR_DLSS_SDK_DIR}/lib/Windows_x86_64/x64")
	else()
		set(_psr_ngx_lib_dir "${PSR_RTX_VIDEO_SDK_DIR}/lib/Windows/x64")
	endif()
	file(COPY "${_psr_ngx_lib_dir}/nvsdk_ngx_d.lib" "${_psr_ngx_lib_dir}/nvsdk_ngx_d_dbg.lib"
		DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ngx_sdk")
	target_link_libraries(distalink_nvidia PRIVATE d3d11
		optimized "${CMAKE_CURRENT_BINARY_DIR}/ngx_sdk/nvsdk_ngx_d.lib"
		debug "${CMAKE_CURRENT_BINARY_DIR}/ngx_sdk/nvsdk_ngx_d_dbg.lib")

	# Distalink.exe does not link the module (it loads it), but they are built together.
	add_dependencies(Distalink distalink_nvidia)
	message(STATUS "NVIDIA module: distalink_nvidia.dll in ${_psr_nvidia_out}")
endif()

if(_psr_have_dlss)
	message(STATUS "DLSS SDK: ${PSR_DLSS_SDK_DIR}")
	target_compile_definitions(distalink_nvidia PRIVATE PSR_HAVE_DLSS)
	# Before the RTX Video SDK's folder: both carry the NGX headers, these are newer.
	target_include_directories(distalink_nvidia SYSTEM PRIVATE "${PSR_DLSS_SDK_DIR}/include")
	if(EXISTS "${PSR_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll")
		add_custom_command(TARGET distalink_nvidia POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PSR_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll" "${_psr_nvidia_out}"
			VERBATIM)
	endif()
elseif(PSR_USE_NVIDIA_SDKS)
	message(STATUS "DLSS SDK: not found (DLSS mode disabled)")
endif()

if(_psr_have_rtx_video)
	message(STATUS "RTX Video SDK: ${PSR_RTX_VIDEO_SDK_DIR}")
	target_compile_definitions(distalink_nvidia PRIVATE PSR_HAVE_RTX_VIDEO)
	target_include_directories(distalink_nvidia SYSTEM PRIVATE "${PSR_RTX_VIDEO_SDK_DIR}/include")
	# Only the features the application uses are shipped.
	# (nvngx_vsr: RTX Video Super Resolution, nvngx_truehdr: RTX Video HDR)
	foreach(feature nvngx_vsr nvngx_truehdr)
		if(EXISTS "${PSR_RTX_VIDEO_SDK_DIR}/bin/Windows/x64/rel/${feature}.dll")
			add_custom_command(TARGET distalink_nvidia POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PSR_RTX_VIDEO_SDK_DIR}/bin/Windows/x64/rel/${feature}.dll" "${_psr_nvidia_out}"
				VERBATIM)
		endif()
	endforeach()
elseif(PSR_USE_NVIDIA_SDKS)
	message(STATUS "RTX Video SDK: not found (RTX VSR direct control disabled)")
endif()

# The upscalers that only exist for Direct3D 12 -- AMD FSR, Intel XeSS -- live in a
# second separate module, distalink_upscalers.dll (sources in ../upscalers, MIT
# licence), loaded at run time from the "upscalers" folder next to Distalink.exe.
# It is built when the kit of at least one of them is in third_party/upscalers
# (see its LISEZMOI.txt): each technology is compiled in when its headers are
# found, and its libraries are copied next to the module.
target_include_directories(Distalink PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../upscalers/include")
option(PSR_USE_UPSCALER_SDKS "Build the upscalers module from what is found in third_party/upscalers" ON)
set(PSR_UPSCALERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/upscalers" CACHE PATH "Folder of the FSR and XeSS kits (optional)")
set(_psr_fsr_kit "${PSR_UPSCALERS_DIR}/fsr/Kits/FidelityFX")
set(_psr_xess_kit "${PSR_UPSCALERS_DIR}/xess")
set(_psr_have_fsr OFF)
set(_psr_have_xess OFF)
if(EXISTS "${_psr_fsr_kit}/upscalers/include/ffx_upscale.h" AND EXISTS "${_psr_fsr_kit}/signedbin/amd_fidelityfx_loader_dx12.dll")
	set(_psr_have_fsr ON)
endif()
if(EXISTS "${_psr_xess_kit}/inc/xess/xess_d3d12.h" AND EXISTS "${_psr_xess_kit}/bin/libxess.dll")
	set(_psr_have_xess ON)
endif()
if(PSR_USE_UPSCALER_SDKS AND (_psr_have_fsr OR _psr_have_xess))
	set(_psr_upscalers_out "${CMAKE_CURRENT_BINARY_DIR}/upscalers")
	add_library(distalink_upscalers SHARED "${CMAKE_CURRENT_SOURCE_DIR}/../upscalers/src/UpscalersModule.cpp")
	set_target_properties(distalink_upscalers PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${_psr_upscalers_out}"
		PDB_OUTPUT_DIRECTORY "${_psr_upscalers_out}")
	target_include_directories(distalink_upscalers PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../upscalers/include")
	target_compile_definitions(distalink_upscalers PRIVATE
		UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
		_WIN32_WINNT=0x0A00
		PSR_VERSION="${PROJECT_VERSION}")
	target_compile_options(distalink_upscalers PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc
		/wd4100   # unreferenced parameter
		$<$<CONFIG:Release,RelWithDebInfo>:/Zi /O2 /Gy>)
	target_link_options(distalink_upscalers PRIVATE $<$<CONFIG:Release,RelWithDebInfo>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)
	target_link_libraries(distalink_upscalers PRIVATE d3d11 d3d12 dxgi dxguid)
	add_dependencies(Distalink distalink_upscalers)
	message(STATUS "Upscalers module: distalink_upscalers.dll in ${_psr_upscalers_out}")

	# AMD FSR: the interface's headers, and AMD's signed libraries next to the module
	# (the loader finds the upscaler library beside itself, or the one a Radeon
	# driver brings).
	if(_psr_have_fsr)
		message(STATUS "FSR SDK: ${_psr_fsr_kit}")
		target_compile_definitions(distalink_upscalers PRIVATE PSR_HAVE_FSR)
		target_include_directories(distalink_upscalers SYSTEM PRIVATE "${_psr_fsr_kit}/api/include" "${_psr_fsr_kit}/upscalers/include")
		foreach(library amd_fidelityfx_loader_dx12 amd_fidelityfx_upscaler_dx12)
			add_custom_command(TARGET distalink_upscalers POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_psr_fsr_kit}/signedbin/${library}.dll" "${_psr_upscalers_out}"
				VERBATIM)
		endforeach()
	else()
		message(STATUS "FSR SDK: not found (no FSR)")
	endif()

	# Intel XeSS: its headers, and Intel's library next to the module.
	if(_psr_have_xess)
		message(STATUS "XeSS SDK: ${_psr_xess_kit}")
		target_compile_definitions(distalink_upscalers PRIVATE PSR_HAVE_XESS)
		target_include_directories(distalink_upscalers SYSTEM PRIVATE "${_psr_xess_kit}/inc")
		add_custom_command(TARGET distalink_upscalers POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_psr_xess_kit}/bin/libxess.dll" "${_psr_upscalers_out}"
			VERBATIM)
	else()
		message(STATUS "XeSS SDK: not found (no XeSS)")
	endif()
elseif(PSR_USE_UPSCALER_SDKS)
	message(STATUS "Upscalers module: not built (no FSR or XeSS kit in third_party/upscalers)")
endif()

# Debug information in release builds too: it is what makes a crash dump readable.
target_compile_options(Distalink PRIVATE $<$<CONFIG:Release,RelWithDebInfo>:/Zi /O2 /Gy>)
target_link_options(Distalink PRIVATE $<$<CONFIG:Release,RelWithDebInfo>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)

# Exercise the streaming input path with an SDL virtual controller on demand.
# A pretend Xbox (streaming servers and console) for testing Xbox remote play
# without a console or an account: tests/xbox_fake_console.cpp.
add_executable(xbox_fake_console EXCLUDE_FROM_ALL ../tests/xbox_fake_console.cpp)
target_compile_options(xbox_fake_console PRIVATE /utf-8 /EHsc /permissive- /Zc:__cplusplus)
target_link_libraries(xbox_fake_console PRIVATE ${PSR_DATACHANNEL} Opus::opus nlohmann_json::nlohmann_json ws2_32)

add_executable(psr_input_check EXCLUDE_FROM_ALL
	../tests/input_check.cpp src/input/InputHub.cpp src/input/MouseGyro.cpp src/util/Log.cpp src/util/Strings.cpp)
target_include_directories(psr_input_check PRIVATE src "${CMAKE_CURRENT_SOURCE_DIR}/../core/include")
target_compile_definitions(psr_input_check PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(psr_input_check PRIVATE /utf-8 /EHsc /W4)
target_link_libraries(psr_input_check PRIVATE SDL3::SDL3 WIL::WIL nlohmann_json::nlohmann_json
	"${PSR_CORE_DIR}/distalink_core.lib" crypt32)

# The parts that are plain logic, on made-up figures: the detector of the game's
# cadence (frame generation), the lookout, the display pacer and the clock it goes
# by, the watch kept on NVIDIA Reflex's wait, the pictures behind the interface.
# tests/logic_check.cpp.
add_executable(psr_logic_check EXCLUDE_FROM_ALL
	../tests/logic_check.cpp src/app/Dlss5File.cpp src/capture/CaptureFormats.cpp src/app/Scenes.cpp src/app/StreamWatch.cpp src/render/ArrivalPace.cpp src/render/Backdrop.cpp src/render/Cadence.cpp src/render/ColorTable.cpp src/render/DisplayPacer.cpp
	src/render/MotionTimeline.cpp src/render/NetworkPlan.cpp src/render/RefreshClock.cpp src/render/ReflexWatch.cpp
	src/util/Log.cpp src/util/Picture.cpp src/util/Strings.cpp src/util/WindowCapture.cpp)
target_include_directories(psr_logic_check PRIVATE src)
target_compile_definitions(psr_logic_check PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(psr_logic_check PRIVATE /utf-8 /EHsc /W4)
target_link_libraries(psr_logic_check PRIVATE WIL::WIL crypt32 wintrust version windowscodecs ole32)

# The lists of games last played: how the answers of PlayStation Network and of Xbox Live are
# read, and what is kept of them. tests/games_check.cpp.
add_executable(psr_games_check EXCLUDE_FROM_ALL
	../tests/games_check.cpp src/app/Games.cpp src/render/Backdrop.cpp
	src/util/Files.cpp src/util/Https.cpp src/util/Log.cpp src/util/Picture.cpp src/util/Strings.cpp src/util/Text.cpp src/util/WindowCapture.cpp)
target_include_directories(psr_games_check PRIVATE src)
target_compile_definitions(psr_games_check PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(psr_games_check PRIVATE /utf-8 /EHsc /W4)
target_link_libraries(psr_games_check PRIVATE WIL::WIL nlohmann_json::nlohmann_json crypt32 winhttp windowscodecs ole32)

# How one file is taken out of a package its owner publishes (the libraries NVIDIA gives nobody
# else to give): from a small server on this computer. tests/package_check.cpp.
add_executable(psr_package_check EXCLUDE_FROM_ALL
	../tests/package_check.cpp src/app/PackagePart.cpp src/util/Https.cpp src/util/Log.cpp src/util/Sha256.cpp src/util/Strings.cpp src/util/Text.cpp)
target_include_directories(psr_package_check PRIVATE src)
target_compile_definitions(psr_package_check PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 PSR_VERSION="${PROJECT_VERSION}")
target_compile_options(psr_package_check PRIVATE /utf-8 /EHsc /W4)
target_link_libraries(psr_package_check PRIVATE ZLIB::ZLIB nlohmann_json::nlohmann_json crypt32 bcrypt winhttp ws2_32)

# What plays a capture card, with a pretend one (distalink_fake_card.dll) that Windows lists
# like a real one: tests/capture_check.cpp, tests/fake_card.cpp.
add_library(distalink_fake_card SHARED EXCLUDE_FROM_ALL ../tests/fake_card.cpp ../tests/fake_card.def)
add_executable(psr_capture_check EXCLUDE_FROM_ALL
	../tests/capture_check.cpp src/capture/CaptureDevices.cpp src/capture/CaptureFormats.cpp src/capture/CapturePicture.cpp src/capture/CaptureSound.cpp
	src/capture/DirectShowCapture.cpp src/capture/MediaFoundationCapture.cpp src/util/Log.cpp src/util/Strings.cpp)
add_dependencies(psr_capture_check distalink_fake_card)
foreach(target distalink_fake_card psr_capture_check)
	target_include_directories(${target} PRIVATE src ${FFMPEG_INCLUDE_DIRS})
	target_link_directories(${target} PRIVATE ${FFMPEG_LIBRARY_DIRS})
	target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
	target_compile_options(${target} PRIVATE /utf-8 /EHsc /W4 /permissive- /Zc:__cplusplus /wd4100 /wd4324)
	target_link_libraries(${target} PRIVATE WIL::WIL ${FFMPEG_LIBRARIES} mfplat mf mfreadwrite mfuuid strmiids cfgmgr32 avrt propsys ole32 oleaut32 uuid
		user32 advapi32 crypt32 bcrypt ws2_32 dbghelp)
endforeach()

foreach(target Distalink psr_input_check)
	add_custom_command(TARGET ${target} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PSR_CORE_DIR}/distalink_core.dll" "$<TARGET_FILE_DIR:${target}>"
		VERBATIM)
endforeach()
