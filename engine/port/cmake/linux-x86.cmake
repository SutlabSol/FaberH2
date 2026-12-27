# OpenH2 Native Port - Linux x86 (32-bit ILP32) CMake Toolchain Template
# Preserves 32-bit pointer width and struct layouts matching the Xbox/Win32 targets.
# Prerequisites on Linux: gcc-multilib / g++-multilib (or clang with -m32), libsdl3-dev, libvulkan-dev.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)

if(NOT DEFINED CMAKE_C_COMPILER)
	set(CMAKE_C_COMPILER clang)
endif()
if(NOT DEFINED CMAKE_CXX_COMPILER)
	set(CMAKE_CXX_COMPILER clang++)
endif()

set(CMAKE_C_FLAGS_INIT "-m32 -msse2 -fPIC")
set(CMAKE_CXX_FLAGS_INIT "-m32 -msse2 -fPIC -std=c++14")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-m32")

add_compile_definitions(
	OPENH2_NATIVE
	OPENH2_PLATFORM_LINUX
	OPENH2_USE_SDL3
)
