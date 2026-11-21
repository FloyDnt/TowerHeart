th_add_library(th_save
    FOLDER "Formats"
    HEADERS
        include/th/save/slot.hpp
    SOURCES
        src/slot.cpp
    PUBLIC_DEPS th::container th::image th::map
)
