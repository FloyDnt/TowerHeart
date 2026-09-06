th_add_library(th_script
    FOLDER "Formats"
    HEADERS
        include/th/script/lua50.hpp
    SOURCES
        src/lua50.cpp
        src/disassemble.cpp
        src/decompile.cpp
    PUBLIC_DEPS th::container
)
