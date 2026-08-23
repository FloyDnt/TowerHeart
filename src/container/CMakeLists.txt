th_add_library(th_container
    FOLDER "Core"
    HEADERS
        include/th/container/list.hpp
        include/th/container/file_kind.hpp
        include/th/container/pack.hpp
        include/th/container/tree.hpp
    SOURCES
        src/list.cpp
        src/file_kind.cpp
        src/pack.cpp
        src/tree.cpp
    PUBLIC_DEPS th::core
)
