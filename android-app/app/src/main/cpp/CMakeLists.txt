cmake_minimum_required(VERSION 3.22.1)
project(gimp_compositor LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Android 16 (API 36) 16 KB ELF page alignment requirement
add_link_options("-Wl,-z,max-page-size=16384")

set(GIMP_SYSROOT "" CACHE PATH "Cross-compiled arm64-v8a dependency sysroot")
set(GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated")

set(COMPOSITOR_SOURCES
    jni_bridge.cpp
    gles_renderer.cpp
    keymap.cpp
    process_launcher.cpp
    compositor.cpp
)

set(HAS_WAYLAND FALSE)
if(EXISTS "${GIMP_SYSROOT}/lib/libwayland-server.so"
   AND EXISTS "${GIMP_SYSROOT}/include/wayland-server.h"
   AND EXISTS "${GEN_DIR}/xdg-shell-protocol.c"
   AND EXISTS "${GEN_DIR}/tablet-unstable-v2-protocol.c")
    set(HAS_WAYLAND TRUE)
    list(APPEND COMPOSITOR_SOURCES
        "${GEN_DIR}/xdg-shell-protocol.c"
        "${GEN_DIR}/tablet-unstable-v2-protocol.c"
    )
    message(STATUS "Building gimp_compositor with FULL libwayland-server + xdg-shell + tablet-v2")
else()
    message(STATUS "Building gimp_compositor in GLES3 bootstrap mode (libwayland-server not staged yet)")
endif()

add_library(gimp_compositor SHARED ${COMPOSITOR_SOURCES})

target_include_directories(gimp_compositor PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${GEN_DIR}"
)

find_library(ANDROID_LIB android)
find_library(LOG_LIB log)
find_library(EGL_LIB EGL)
find_library(GLESV3_LIB GLESv3)

target_link_libraries(gimp_compositor
    ${ANDROID_LIB}
    ${LOG_LIB}
    ${EGL_LIB}
    ${GLESV3_LIB}
)

if(HAS_WAYLAND)
    target_compile_definitions(gimp_compositor PRIVATE HAVE_WAYLAND_SERVER=1)
    target_include_directories(gimp_compositor PRIVATE "${GIMP_SYSROOT}/include")
    add_library(wayland_server_prebuilt SHARED IMPORTED)
    set_target_properties(wayland_server_prebuilt PROPERTIES
        IMPORTED_LOCATION "${GIMP_SYSROOT}/lib/libwayland-server.so"
    )
    target_link_libraries(gimp_compositor wayland_server_prebuilt)
endif()
