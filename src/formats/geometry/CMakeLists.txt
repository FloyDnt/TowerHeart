th_add_library(th_geometry
    FOLDER "Formats"
    HEADERS
        include/th/geometry/model.hpp
        include/th/geometry/loader.hpp
        include/th/geometry/material_class.hpp
    SOURCES
        src/loader.cpp
        src/material_class.cpp
        src/skinning.cpp
        src/helper_box.cpp
    PUBLIC_DEPS th::container
)
