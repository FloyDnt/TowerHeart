th_add_library(th_video
    FOLDER "Formats"
    HEADERS
        include/th/video/video.hpp
    SOURCES
        src/video.cpp
    PUBLIC_DEPS th::core
)

# Without FFmpeg the library still builds: video files are listed and their
# headers read, decoding and writing report that they are not in the binary.
if(TH_WITH_FFMPEG)
    # More than one find module for FFmpeg can be in reach here (Qt brings its
    # own along) and they disagree about what they set and about telling the
    # debug libraries from the release ones. The package the manifest installed
    # puts its own module directory on the path when it is asked for, so an
    # empty path for the call leaves exactly that one to answer.
    set(th_module_path "${CMAKE_MODULE_PATH}")
    set(CMAKE_MODULE_PATH "")
    find_package(FFMPEG QUIET)
    set(CMAKE_MODULE_PATH "${th_module_path}")
    if(NOT FFMPEG_FOUND)
        find_package(FFMPEG REQUIRED)
    endif()

    target_sources(th_video PRIVATE src/ffmpeg.hpp src/ffmpeg.cpp src/decode_ffmpeg.cpp src/encode_ffmpeg.cpp)
    target_include_directories(th_video SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(th_video PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(th_video PRIVATE ${FFMPEG_LIBRARIES})
else()
    target_sources(th_video PRIVATE src/decode_absent.cpp src/encode_absent.cpp)
    message(STATUS "TowerHeart: video decoding and media export skipped (TH_WITH_FFMPEG is off)")
endif()
