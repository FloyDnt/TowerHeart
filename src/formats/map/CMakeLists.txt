th_add_library(th_map
    FOLDER "Formats"
    HEADERS
        include/th/map/environment.hpp
        include/th/map/map.hpp
        include/th/map/placement.hpp
        include/th/map/template_index.hpp
        include/th/map/texture_set.hpp
    SOURCES
        src/environment.cpp
        src/map.cpp
        src/placement.cpp
        src/template_index.cpp
        src/texture_set.cpp
    PUBLIC_DEPS th::container
)
