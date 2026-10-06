th_add_library(th_interface
    FOLDER "Formats"
    HEADERS
        include/th/interface/layout.hpp
    SOURCES
        src/layout.cpp
    PUBLIC_DEPS th::container
)
