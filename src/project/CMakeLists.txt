th_add_library(th_project
    FOLDER "Project"
    HEADERS
        include/th/project/project.hpp
        include/th/project/catalog.hpp
        include/th/project/chunk_index.hpp
        include/th/project/pack_cache.hpp
    SOURCES
        src/project.cpp
        src/catalog.cpp
        src/chunk_index.cpp
        src/pack_cache.cpp
    PUBLIC_DEPS th::container
)
