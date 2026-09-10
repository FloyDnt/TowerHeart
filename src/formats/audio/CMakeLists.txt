th_add_library(th_audio
    FOLDER "Formats"
    HEADERS
        include/th/audio/audio.hpp
    SOURCES
        src/codecs.hpp
        src/audio.cpp
        src/encode_wave.cpp
    PUBLIC_DEPS th::container
)

# The wave and MP3 readers are single header libraries, so there is no package
# config to find, only their headers. Without them the library still builds:
# records are read and probed, decoding reports that it is not in the binary.
find_path(TH_DR_WAV_INCLUDE_DIR NAMES dr_wav.h)
find_path(TH_MINIMP3_INCLUDE_DIR NAMES minimp3/minimp3_ex.h)

if(TH_DR_WAV_INCLUDE_DIR AND TH_MINIMP3_INCLUDE_DIR)
    target_sources(th_audio PRIVATE src/decode.cpp src/codec_wave.cpp src/codec_mp3.cpp)
    target_include_directories(th_audio SYSTEM PRIVATE
        ${TH_DR_WAV_INCLUDE_DIR} ${TH_MINIMP3_INCLUDE_DIR})
    # upstream code is kept exactly as released, so it is compiled quietly
    if(MSVC)
        set_source_files_properties(src/codec_wave.cpp src/codec_mp3.cpp PROPERTIES COMPILE_OPTIONS "/W0")
    else()
        set_source_files_properties(src/codec_wave.cpp src/codec_mp3.cpp PROPERTIES COMPILE_OPTIONS "-w")
    endif()
else()
    target_sources(th_audio PRIVATE src/decode_absent.cpp)
    message(STATUS "TowerHeart: audio decoding skipped (dr_wav / minimp3 headers not found)")
endif()
