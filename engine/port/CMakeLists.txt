cmake_minimum_required(VERSION 3.20)
project(FaberH2 VERSION 0.15.1 LANGUAGES C CXX)

if(NOT MSVC)
	message(FATAL_ERROR "OpenH2 native port currently requires MSVC x86.")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
	message(FATAL_ERROR "OpenH2 native port requires a 32-bit x86 (Win32) toolchain. Run vcvars32.bat first.")
endif()

set(OPENH2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(OPENH2_SOURCE_DIR "${OPENH2_ROOT}/versions/02.09.27.09809_TU1.5/source")
set(OPENH2_OBJECTS_JSON "${OPENH2_ROOT}/config/halo2_xbox_02.09.27.09809_Mar_20_2007_debug/objects.json")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Generate CMake source lists from the authoritative TU 1.5 objects.json
set(OPENH2_GENERATED_SOURCES_CMAKE "${CMAKE_CURRENT_BINARY_DIR}/openh2_sources.cmake")
execute_process(
	COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gen_sources.py"
		"${OPENH2_OBJECTS_JSON}" "${OPENH2_ROOT}" "${OPENH2_GENERATED_SOURCES_CMAKE}"
	RESULT_VARIABLE GEN_RES
)
if(NOT GEN_RES EQUAL 0)
	message(FATAL_ERROR "Failed to generate source list from ${OPENH2_OBJECTS_JSON}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${OPENH2_OBJECTS_JSON}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gen_sources.py")
include("${OPENH2_GENERATED_SOURCES_CMAKE}")

set(OPENH2_COMMON_INCLUDES
	"${CMAKE_CURRENT_SOURCE_DIR}/include/compat"
	"${CMAKE_CURRENT_SOURCE_DIR}/include/havok_stub"
	"${CMAKE_CURRENT_SOURCE_DIR}/include"
	"${OPENH2_SOURCE_DIR}"
)

# Common flags for Halo 2 C++ sources.
# Note: upstream dc1910ea gates Xbox game code vs Windows tool04/sapien04 code on _XBOX;
# native port hooks isolate themselves from Xbox matching via OPENH2_NATIVE.
# Do NOT pass /Gz (__stdcall default); native build uses __cdecl.
set(OPENH2_GAME_CXX_FLAGS
	/nologo
	/std:c++14
	/permissive
	/Zc:forScope-
	/Zc:wchar_t
	/EHa
	/GS
	/guard:cf
	/arch:SSE
	/DPROFILE
	/D_XBOX
	/DOPENH2_NATIVE
	/DCOMPILING_ROCKALL_LIBRARY
	/D_CRT_SECURE_NO_WARNINGS
	/D_CRT_NONSTDC_NO_WARNINGS
	/D_WINSOCK_DEPRECATED_NO_WARNINGS
	/FIport_force_include.h
	/wd4005 /wd4018 /wd4065 /wd4099 /wd4101 /wd4146
	/wd4244 /wd4267 /wd4305 /wd4309 /wd4311 /wd4312
	/wd4477 /wd4554 /wd4800 /wd4838 /wd4996
)

# Static libraries mirroring objects.json
# Phase 3A: use modern zlib 1.3.2 from third_party/zlib (retires TU 1.5 zlib 1.1.4)
set(OPENH2_ZLIB_132_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/adler32.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/crc32.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/deflate.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inffast.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inflate.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inftrees.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/trees.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/uncompr.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/zutil.c"
)
add_library(openh2_zlib STATIC ${OPENH2_ZLIB_132_SOURCES})
target_include_directories(openh2_zlib PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib")
target_compile_options(openh2_zlib PRIVATE
	/nologo /TC /arch:SSE
	/GS
	/guard:cf
	/DZ_PREFIX
	/D_CRT_SECURE_NO_WARNINGS
	/wd4018 /wd4244 /wd4267 /wd4996
)

foreach(lib_name blamlib objectslib networkinglib graphicslib executable_shared)
	string(TOUPPER "${lib_name}" lib_upper)
	add_library(openh2_${lib_name} STATIC ${OPENH2_${lib_upper}_SOURCES})
	target_include_directories(openh2_${lib_name} PRIVATE ${OPENH2_COMMON_INCLUDES})
	target_compile_options(openh2_${lib_name} PRIVATE ${OPENH2_GAME_CXX_FLAGS})
endforeach()

file(GLOB_RECURSE OPENH2_PORT_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)
list(FILTER OPENH2_PORT_SOURCES EXCLUDE REGEX "m1_link_stubs\\.cpp$")
list(FILTER OPENH2_PORT_SOURCES EXCLUDE REGEX "src/launcher/")
if(WIN32)
	list(FILTER OPENH2_PORT_SOURCES EXCLUDE REGEX "src/platform/posix/")
	list(FILTER OPENH2_PORT_SOURCES EXCLUDE REGEX "src/window/")
endif()
add_library(openh2_port STATIC ${OPENH2_PORT_SOURCES})
target_include_directories(openh2_port PRIVATE
	${OPENH2_COMMON_INCLUDES}
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan/include"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib"
)
target_compile_options(openh2_port PRIVATE ${OPENH2_GAME_CXX_FLAGS} /DZ_PREFIX)

add_executable(openh2
	"${CMAKE_CURRENT_SOURCE_DIR}/src/shell/shell_main.cpp"
)
target_include_directories(openh2 PRIVATE ${OPENH2_COMMON_INCLUDES})
target_compile_options(openh2 PRIVATE ${OPENH2_GAME_CXX_FLAGS})

target_link_libraries(openh2 PRIVATE
	openh2_port
	openh2_executable_shared
	openh2_blamlib
	openh2_objectslib
	openh2_networkinglib
	openh2_graphicslib
	openh2_zlib
	ws2_32
	winhttp
	advapi32
	winmm
	dbghelp
	bcrypt
	user32
	gdi32
	shell32
	comdlg32
	mfplat
	mfreadwrite
	mfuuid
	shlwapi
	ole32
)

target_link_options(openh2 PRIVATE
	/LARGEADDRESSAWARE
	/DYNAMICBASE
	/NXCOMPAT
	/SAFESEH
	/GUARD:CF
	/SUBSYSTEM:CONSOLE
	/STACK:4194304
	/DEBUG
	/MAP
)
set_target_properties(openh2 PROPERTIES OUTPUT_NAME "faberh2_engine")

# Asset-free C++ unit test executable (Milestone 13)
add_executable(openh2_tests
	"${CMAKE_CURRENT_SOURCE_DIR}/tests/openh2_unit_tests.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/rasterizer/vulkan/vk_decode.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/ed25519.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/hl_listing.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/mp_sync.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/halostats_telemetry.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/content/custom_map_manager.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/ares_live_client.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/networking/network_compat.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/config/config_toml.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/launcher_logic.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/xiso_reader.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/utility_drive.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/async_io_native.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/input/raw_mouse_aim.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/input/kbm_controls.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/input/input_bindings.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/rasterizer/frame_interp.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/physics/havok_geom_native.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/physics/havok_mopp_vm.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/save_guard.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/faberlive_profile.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/rasterizer/visual_parity.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/sound/reverb_dsp.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/sound/spatial_audio.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/bink/bink1_decoder.cpp"
)
target_include_directories(openh2_tests PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/include"
	"${CMAKE_CURRENT_SOURCE_DIR}/src"
	"${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib"
)
target_compile_options(openh2_tests PRIVATE
	/nologo
	/std:c++14
	/EHsc
	/DOPENH2_UNIT_TEST
	/DZ_PREFIX
	/D_CRT_SECURE_NO_WARNINGS
	/D_WINSOCK_DEPRECATED_NO_WARNINGS
	/wd4244 /wd4267 /wd4996
)
target_link_libraries(openh2_tests PRIVATE
	openh2_zlib
	ws2_32
	advapi32
	bcrypt
	winhttp
)
set_target_properties(openh2_tests PROPERTIES OUTPUT_NAME "faberh2_tests")

# Standalone external desktop GUI launcher (no tag injection, shares config_toml + input_bindings + xiso_reader)
add_executable(openh2_launcher WIN32
	"${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/launcher_main.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/launcher_logic.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/config/config_toml.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/input/input_bindings.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/platform/xiso_reader.cpp"
)
target_include_directories(openh2_launcher PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/include"
	"${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_options(openh2_launcher PRIVATE
	/nologo
	/std:c++14
	/EHsc
	/GS
	/guard:cf
	/DOPENH2_LAUNCHER
	/DOPENH2_UNIT_TEST
	/D_CRT_SECURE_NO_WARNINGS
	/wd4244 /wd4267 /wd4996
)
target_link_options(openh2_launcher PRIVATE
	/DYNAMICBASE
	/NXCOMPAT
	/SAFESEH
	/GUARD:CF
)
target_link_libraries(openh2_launcher PRIVATE
	comctl32
	comdlg32
	shell32
	user32
	gdi32
	advapi32
	ole32
)
