th_add_library(th_map
    FOLDER "Formats"
    HEADERS
        include/th/map/environment.hpp
        include/th/map/map.hpp
        include/th/map/map_file.hpp
        include/th/map/placement.hpp
        include/th/map/references.hpp
        include/th/map/script_calls.hpp
        include/th/map/script_index.hpp
        include/th/map/stage.hpp
        include/th/map/template_index.hpp
        include/th/map/texture_set.hpp
    SOURCES
        src/environment.cpp
        src/map.cpp
        src/map_file.cpp
        src/placement.cpp
        src/references.cpp
        src/script_calls.cpp
        src/script_index.cpp
        src/stage.cpp
        src/template_index.cpp
        src/texture_set.cpp
    PUBLIC_DEPS th::container th::script
)
