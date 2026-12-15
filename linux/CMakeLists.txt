cmake_minimum_required(VERSION 3.24)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_C_COMPILER "clang" CACHE STRING "C compiler" FORCE)
set(CMAKE_CXX_COMPILER "clang++" CACHE STRING "C++ compiler" FORCE)

# set (CMAKE_C_FLAGS "" CACHE STRING "C flags" FORCE)
# set (CMAKE_CXX_FLAGS "" CACHE STRING "C++ flags" FORCE)

project(AziAudio LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
set(CMAKE_INSTALL_RPATH "$ORIGIN/../../rt")
set(CMAKE_BUILD_RPATH "$ORIGIN/../../rt")
set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)

# Optional: keep the source tree clean by using an out-of-source build.
if("${CMAKE_SOURCE_DIR}" STREQUAL "${CMAKE_BINARY_DIR}")
    message(WARNING "In-source build detected. It is recommended to build in a separate directory.")
endif()

add_compile_options(
    -mssse3
    -fms-extensions
    -fdelayed-template-parsing
    -Wno-incompatible-pointer-types
    -ggdb
    -ivfsoverlay ${CMAKE_SOURCE_DIR}/dows-release/win.yaml
    -I/dows
#    -fsanitize=address
)
#add_link_options(-fsanitize=address)

include_directories(SYSTEM dows-release/include dows-release/idl)
include_directories(
    ../AziAudio
    ../AziAudio/Mupen64plusHLE
    faudio/include
    ../../sdl-release/include
)

# TODO: enable LTO for Release when ready.
# add_compile_options($<$<CONFIG:Release>:-flto=thin>)

add_library(AziAudio SHARED
    ../AziAudio/ABI1.cpp
    ../AziAudio/ABI2.cpp
    ../AziAudio/ABI3.cpp
    ../AziAudio/ABI3mp3.cpp
    ../AziAudio/ABI_Adpcm.cpp
    ../AziAudio/ABI_Buffers.cpp
    ../AziAudio/ABI_Envmixer.cpp
    ../AziAudio/ABI_Filters.cpp
    ../AziAudio/ABI_MixerInterleave.cpp
    ../AziAudio/ABI_Resample.cpp
    ../AziAudio/Configuration.cpp
    ../AziAudio/HLEMain.cpp
    ../AziAudio/main.cpp
    ../AziAudio/Mupen64plusHLE/audio.c
    ../AziAudio/Mupen64plusHLE/memory.c
    ../AziAudio/Mupen64plusHLE/Mupen64Support.c
    ../AziAudio/Mupen64plusHLE/musyx.c
    ../AziAudio/NoSoundDriver.cpp
    ../AziAudio/QueueExecutor.cpp
    ../AziAudio/SoundDriver.cpp
    ../AziAudio/SoundDriverFactory.cpp
    ../AziAudio/SoundDriverInterface.cpp
    ../AziAudio/SoundDriverLegacy.cpp
    ../AziAudio/XAudio2SoundDriverModern.cpp
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/AziAudio.res
    xapo.c
    xaudio_allocator.c
    xaudio_dll.c
    faudio/src/F3DAudio.c
    #FACT3D.c
    #FACT.c
    #FACT_internal.c
    faudio/src/FAPOBase.c
    #faudio/src/FAPOFX.c
    #faudio/src/FAPOFX_echo.c
    #faudio/src/FAPOFX_eq.c
    #faudio/src/FAPOFX_masteringlimiter.c
    #faudio/src/FAPOFX_reverb.c
    faudio/src/FAudio.c
    faudio/src/FAudioFX_reverb.c
    faudio/src/FAudioFX_volumemeter.c
    faudio/src/FAudio_internal.c
    faudio/src/FAudio_internal_simd.c
    faudio/src/FAudio_operationset.c
    faudio/src/FAudio_platform_sdl3.c
)

add_custom_command(
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/AziAudio.res
    COMMAND env ASAN_OPTIONS=detect_leaks=0 ${CMAKE_SOURCE_DIR}/dows-release/wrc
        -I${CMAKE_SOURCE_DIR}/../AziAudio
        -I${CMAKE_SOURCE_DIR}/dows-release/include
        -I${CMAKE_SOURCE_DIR}/dows-release/idl
        -o ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/AziAudio.res
        ${CMAKE_SOURCE_DIR}/../AziAudio/resource.rc
    DEPENDS ${CMAKE_SOURCE_DIR}/../AziAudio/resource.rc ${CMAKE_SOURCE_DIR}/../AziAudio/resource.h
    COMMENT "Compiling resource.rc with wrc"
    VERBATIM
)
add_custom_target(aziaudio_res ALL DEPENDS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/AziAudio.res)

target_compile_definitions(AziAudio PRIVATE
    DOWS __WINESRC__ WINE_UNICODE_NATIVE WINE_UNIX_LIB _M_X64
    WINVER=0x0600 _WIN32_WINNT=0x0600 _WIN32_IE=0x0600 _RICHEDIT_VER=0x0300
    ENABLE_BACKEND_XAUDIO2 _CRT_SECURE_NO_WARNINGS XAUDIO2_VER=7
    _WCHAR_T_DEFINED _WCTYPE_T_DEFINED
    FAUDIO_SDL3_PLATFORM
)

target_compile_options(AziAudio PRIVATE -fvisibility=default)

target_link_directories(AziAudio PRIVATE ${CMAKE_SOURCE_DIR}/dows-release/lib)

add_dependencies(AziAudio aziaudio_res)

target_link_options(AziAudio PRIVATE "-Wl,--version-script=${CMAKE_SOURCE_DIR}/azi.sym")
