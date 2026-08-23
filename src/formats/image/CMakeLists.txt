th_add_library(th_image
    FOLDER "Formats"
    HEADERS
        include/th/image/image.hpp
        include/th/image/dds.hpp
    SOURCES
        src/image.cpp
        src/dds.cpp
    PUBLIC_DEPS th::container
)
