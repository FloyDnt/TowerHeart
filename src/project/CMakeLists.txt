th_add_library(th_project
    FOLDER "Project"
    HEADERS
        include/th/project/project.hpp
        include/th/project/animation_index.hpp
        include/th/project/catalog.hpp
        include/th/project/chunk_index.hpp
        include/th/project/installation_packs.hpp
        include/th/project/pack_cache.hpp
        include/th/project/pack_scripts.hpp
    SOURCES
        src/project.cpp
        src/animation_index.cpp
        src/catalog.cpp
        src/chunk_index.cpp
        src/installation_packs.cpp
        src/pack_cache.cpp
        src/pack_scripts.cpp
    PUBLIC_DEPS th::container th::geometry th::script
)
