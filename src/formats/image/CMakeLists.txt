th_add_library(th_image
    FOLDER "Formats"
    HEADERS
        include/th/image/image.hpp
        include/th/image/dds.hpp
        include/th/image/loader.hpp
    SOURCES
        src/image.cpp
        src/dds.cpp
        src/loader.cpp
    PUBLIC_DEPS th::container
)
