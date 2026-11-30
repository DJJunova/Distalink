# distalink_core.dll -- the Remote Play protocol (chiaki-ng) behind a small C ABI.
#
# Built with GCC (MinGW-w64 / UCRT), the same compiler family chiaki-ng uses for
# its official Windows release, and linked statically so the DLL only depends on
# Windows system libraries.
cmake_minimum_required(VERSION 3.24)
project(distalink_core C)

if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
	message(FATAL_ERROR "distalink_core must be built with GCC (MinGW-w64). Use scripts/build.ps1.")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(CHIAKI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/chiaki-ng" CACHE PATH "chiaki-ng source tree")
if(NOT EXISTS "${CHIAKI_DIR}/lib/CMakeLists.txt")
	message(FATAL_ERROR "chiaki-ng sources not found in ${CHIAKI_DIR}. Run scripts/fetch-deps.ps1.")
endif()

file(STRINGS "${CHIAKI_DIR}/CMakeLists.txt" _chiaki_version_lines REGEX "set\\(CHIAKI_VERSION_(MAJOR|MINOR|PATCH) ")
set(PSR_CHIAKI_VERSION "")
foreach(_line IN LISTS _chiaki_version_lines)
	string(REGEX MATCH "[0-9]+" _number "${_line}")
	if(PSR_CHIAKI_VERSION STREQUAL "")
		set(PSR_CHIAKI_VERSION "${_number}")
	else()
		set(PSR_CHIAKI_VERSION "${PSR_CHIAKI_VERSION}.${_number}")
	endif()
endforeach()
message(STATUS "chiaki-ng version: ${PSR_CHIAKI_VERSION}")

# ---- chiaki-ng: protocol library only -------------------------------------
set(CHIAKI_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_CLI OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_GUI OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_ANDROID OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_BOREALIS OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_SETSU OFF CACHE STRING "" FORCE)
set(CHIAKI_ENABLE_STEAMDECK_NATIVE OFF CACHE STRING "" FORCE)
set(CHIAKI_ENABLE_STEAM_SHORTCUT OFF CACHE BOOL "" FORCE)
set(CHIAKI_ENABLE_SPEEX OFF CACHE STRING "" FORCE)
set(CHIAKI_ENABLE_FFMPEG_DECODER OFF CACHE STRING "" FORCE)
set(CHIAKI_ENABLE_PI_DECODER OFF CACHE STRING "" FORCE)
set(CHIAKI_LIB_ENABLE_OPUS ON CACHE BOOL "" FORCE)
set(CHIAKI_USE_SYSTEM_JERASURE OFF CACHE STRING "" FORCE)
set(CHIAKI_USE_SYSTEM_NANOPB OFF CACHE STRING "" FORCE)
# Bundled curl: built with Schannel and chiaki-ng's certificate-chain patch,
# exactly like the upstream Windows build.
set(CHIAKI_USE_SYSTEM_CURL OFF CACHE STRING "" FORCE)

# Keep the bundled curl free of optional third-party libraries.
set(CURL_USE_PKGCONFIG OFF CACHE BOOL "" FORCE)
set(CURL_ZLIB OFF CACHE STRING "" FORCE)
set(CURL_BROTLI OFF CACHE BOOL "" FORCE)
set(CURL_ZSTD OFF CACHE BOOL "" FORCE)
set(USE_NGHTTP2 OFF CACHE BOOL "" FORCE)
set(USE_LIBIDN2 OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH OFF CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL OFF CACHE BOOL "" FORCE)
set(PICKY_COMPILER OFF CACHE BOOL "" FORCE)
set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)

# nanopb only needs its runtime; code generation is driven by chiaki's own rules.
set(nanopb_BUILD_GENERATOR OFF CACHE BOOL "" FORCE)

# miniupnpc and curl are static libraries here.
add_compile_definitions(MINIUPNP_STATICLIB)

add_subdirectory("${CHIAKI_DIR}" chiaki-ng EXCLUDE_FROM_ALL)

# ---- the DLL ---------------------------------------------------------------
# GNU ld resolves static archives in order, and miniupnpc / libevent need the
# Windows system libraries after themselves. "Standard libraries" are always
# emitted at the very end of the link line.
set(CMAKE_C_STANDARD_LIBRARIES "${CMAKE_C_STANDARD_LIBRARIES} -liphlpapi -lws2_32 -lbcrypt -lcrypt32")

add_library(distalink_core SHARED
	src/psr_core.c
	src/psr_http.c
	include/psr_core.h)

target_include_directories(distalink_core PUBLIC include)
target_compile_definitions(distalink_core PRIVATE PSR_CHIAKI_VERSION="${PSR_CHIAKI_VERSION}")
target_compile_options(distalink_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(distalink_core PRIVATE chiaki-lib)

set_target_properties(distalink_core PROPERTIES
	PREFIX ""
	OUTPUT_NAME "distalink_core"
	C_VISIBILITY_PRESET hidden)

# Static runtime, a .def file for the MSVC import library, and no accidental
# export of chiaki's own symbols.
target_link_options(distalink_core PRIVATE
	-static
	-static-libgcc
	-Wl,--exclude-all-symbols
	"-Wl,--output-def,${CMAKE_CURRENT_BINARY_DIR}/distalink_core.def")

# ---- checks of the receive path (not part of the product) --------------------
# Built and run on demand by scripts/build-core.ps1 -Check: see tests/receive_check.c.
add_executable(psr_receive_check EXCLUDE_FROM_ALL ../tests/receive_check.c)
target_compile_options(psr_receive_check PRIVATE -Wall -Wextra)
target_link_libraries(psr_receive_check PRIVATE chiaki-lib)
target_link_options(psr_receive_check PRIVATE -static -static-libgcc)

# ---- measure of the receive path (not part of the product) --------------------
# Built and run on demand by scripts/build-core.ps1 -Bench: see tests/receive_bench.c.
find_package(OpenSSL REQUIRED)
add_executable(psr_receive_bench EXCLUDE_FROM_ALL ../tests/receive_bench.c)
target_compile_options(psr_receive_bench PRIVATE -Wall -Wextra)
target_link_libraries(psr_receive_bench PRIVATE chiaki-lib OpenSSL::Crypto)
target_link_options(psr_receive_bench PRIVATE -static -static-libgcc)
