th_add_library(th_audio
    FOLDER "Formats"
    HEADERS
        include/th/audio/audio.hpp
    SOURCES
        src/audio.cpp
    PUBLIC_DEPS th::container
)
