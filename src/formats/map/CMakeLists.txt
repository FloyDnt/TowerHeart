th_add_library(th_map
    FOLDER "Formats"
    HEADERS
        include/th/map/map.hpp
        include/th/map/template_index.hpp
    SOURCES
        src/map.cpp
        src/template_index.cpp
    PUBLIC_DEPS th::container
)
