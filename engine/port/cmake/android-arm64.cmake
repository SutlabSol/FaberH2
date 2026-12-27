# OpenH2 Native Port - Android ARM64 NDK CMake Toolchain Wrapper
# Requires ANDROID_NDK_HOME environment variable pointing to Android NDK r26+.

if(NOT DEFINED ENV{ANDROID_NDK_HOME} OR "$ENV{ANDROID_NDK_HOME}" STREQUAL "")
	message(FATAL_ERROR "ANDROID_NDK_HOME must be set to configure the Android ARM64 backend.")
endif()

set(ANDROID_ABI "arm64-v8a" CACHE STRING "Android ABI")
set(ANDROID_PLATFORM "android-26" CACHE STRING "Android minimum API level")
set(ANDROID_STL "c++_shared" CACHE STRING "Android STL")

include("$ENV{ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake")

add_compile_definitions(
	OPENH2_NATIVE
	OPENH2_PLATFORM_ANDROID
)
