cmake_minimum_required(VERSION 3.24)

set(CMAKE_C_COMPILER "clang" CACHE STRING "C compiler" FORCE)
set(CMAKE_CXX_COMPILER "clang++" CACHE STRING "C++ compiler" FORCE)
project(AziAudio LANGUAGES C CXX)

set(DOWS "${CMAKE_SOURCE_DIR}/dows-release" CACHE PATH "SDK of dows")
include(${DOWS}/cmake/dows.cmake)
set(CMAKE_CXX_STANDARD 20)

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

target_compile_options(AziAudio PRIVATE
    -fdelayed-template-parsing
    -Wno-incompatible-pointer-types
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-register>
)
target_compile_definitions(AziAudio PRIVATE ENABLE_BACKEND_XAUDIO2 XAUDIO2_VER=7 FAUDIO_SDL3_PLATFORM)
target_include_directories(AziAudio PRIVATE
    ../AziAudio
    ../AziAudio/Mupen64plusHLE
    faudio/include
)

target_link_libraries(AziAudio PRIVATE dows::mmdevapi dows::combase dows::dows)

dows_target(AziAudio SYM azi.sym RC ../AziAudio/resource.rc)
