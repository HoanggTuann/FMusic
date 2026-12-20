cmake_minimum_required(VERSION 3.22)
project(fmusic_core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

option(FMUSIC_USE_BASS "Use BASS Audio Library backend" OFF)

# Core logic C++ sources
set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../core")

set(AUDIO_LIBS "")
if(FMUSIC_USE_BASS)
    set(BASS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/app/libs")
    include_directories(${BASS_DIR}/include)
    add_library(bass SHARED IMPORTED)
    set_target_properties(bass PROPERTIES IMPORTED_LOCATION "${BASS_DIR}/${ANDROID_ABI}/libbass.so")
    set(AUDIO_LIBS bass)
else()
    # Support prebuilt FFmpeg under app/libs/${ANDROID_ABI}
    set(FFMPEG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/app/libs")
    if(EXISTS "${FFMPEG_DIR}/${ANDROID_ABI}")
        include_directories(${FFMPEG_DIR}/include)
        foreach(comp avcodec avformat avutil swresample swscale)
            if(EXISTS "${FFMPEG_DIR}/${ANDROID_ABI}/lib${comp}.so")
                add_library(${comp} SHARED IMPORTED)
                set_target_properties(${comp} PROPERTIES IMPORTED_LOCATION "${FFMPEG_DIR}/${ANDROID_ABI}/lib${comp}.so")
                list(APPEND AUDIO_LIBS ${comp})
            endif()
        endforeach()
    endif()

    if(NOT AUDIO_LIBS)
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(FFMPEG libavcodec libavformat libavutil libswresample libswscale)
            if(FFMPEG_FOUND)
                set(AUDIO_LIBS ${FFMPEG_LIBRARIES})
                include_directories(${FFMPEG_INCLUDE_DIRS})
            endif()
        endif()
    endif()

    find_path(AVCODEC_INC libavcodec/avcodec.h
        HINTS ${FFMPEG_DIR}/include /usr/include /usr/include/x86_64-linux-gnu /usr/local/include
    )
    if(AVCODEC_INC)
        include_directories(${AVCODEC_INC})
    endif()
endif()

set(CORE_THIRD_PARTY
    ${CORE_DIR}/third_party/miniz.c
    ${CORE_DIR}/third_party/quickjs-amalgam.c
)
set_source_files_properties(${CORE_THIRD_PARTY} PROPERTIES COMPILE_OPTIONS "-w")

if(FMUSIC_USE_BASS)
    set(DECODER_SOURCES
        ${CORE_DIR}/bass/AudioDecoderBass.cpp
        ${CORE_DIR}/bass/CoverArtBass.cpp
    )
else()
    set(DECODER_SOURCES
        ${CORE_DIR}/AudioDecoder.cpp
        ${CORE_DIR}/CoverArt.cpp
    )
endif()

add_library(fmusic_core SHARED
    app/src/main/cpp/fmusic_jni.cpp
    ${DECODER_SOURCES}
    ${CORE_DIR}/Equalizer.cpp
    ${CORE_DIR}/FFT.cpp
    ${CORE_DIR}/Lyrics.cpp
    ${CORE_DIR}/Transliterator.cpp
    ${CORE_DIR}/ExtensionHost.cpp
    ${CORE_DIR}/Player.cpp
    ${CORE_DIR}/SpectrumAnalyzer.cpp
    ${CORE_DIR}/EqPreset.cpp
    ${CORE_DIR}/PlaylistFile.cpp
    ${CORE_THIRD_PARTY}
)

if(FMUSIC_USE_BASS)
    target_compile_definitions(fmusic_core PRIVATE FMUSIC_USE_BASS=1)
endif()
target_include_directories(fmusic_core PRIVATE ${CORE_DIR} ${CORE_DIR}/third_party)

target_link_libraries(fmusic_core
    ${AUDIO_LIBS}
    android
    log
)
