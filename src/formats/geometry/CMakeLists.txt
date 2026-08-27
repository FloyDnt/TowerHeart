th_add_library(th_geometry
    FOLDER "Formats"
    HEADERS
        include/th/geometry/model.hpp
        include/th/geometry/loader.hpp
    SOURCES
        src/loader.cpp
        src/skinning.cpp
    PUBLIC_DEPS th::container
)
