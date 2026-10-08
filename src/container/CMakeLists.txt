th_add_library(th_container
    FOLDER "Core"
    HEADERS
        include/th/container/list.hpp
        include/th/container/file_kind.hpp
        include/th/container/lzx.hpp
        include/th/container/pack.hpp
        include/th/container/packed_pack.hpp
        include/th/container/tree.hpp
        include/th/container/writer.hpp
    SOURCES
        src/list.cpp
        src/file_kind.cpp
        src/lzx.cpp
        src/pack.cpp
        src/packed_pack.cpp
        src/tree.cpp
        src/writer.cpp
    PUBLIC_DEPS th::core
)
