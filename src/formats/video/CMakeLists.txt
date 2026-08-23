th_add_library(th_video
    FOLDER "Formats"
    HEADERS
        include/th/video/video.hpp
    SOURCES
        src/video.cpp
    PUBLIC_DEPS th::core
)
if(TH_WITH_FFMPEG)
    find_package(FFMPEG REQUIRED)
    target_include_directories(th_video PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(th_video PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(th_video PRIVATE ${FFMPEG_LIBRARIES})
    target_compile_definitions(th_video PRIVATE TH_WITH_FFMPEG=1)
endif()
