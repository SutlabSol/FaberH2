cmake_minimum_required(VERSION 3.20)
project(OpenH2Android VERSION 0.37.4 LANGUAGES C CXX)

# Minimal Android NDK backend scaffold compiling the isolated POSIX/Android platform
# and window layers against Vulkan and Android native_window/log libraries.
add_library(openh2_android SHARED
	"${CMAKE_CURRENT_SOURCE_DIR}/../src/platform/posix/platform_posix.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../src/window/android_window.cpp"
)

target_compile_definitions(openh2_android PRIVATE
	OPENH2_NATIVE
	OPENH2_PLATFORM_ANDROID
)

target_link_libraries(openh2_android PRIVATE
	android
	log
	vulkan
)
