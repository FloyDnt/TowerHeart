th_add_library(th_script
    FOLDER "Formats"
    HEADERS
        include/th/script/call_sites.hpp
        include/th/script/lua50.hpp
    SOURCES
        src/call_sites.cpp
        src/lua50.cpp
        src/disassemble.cpp
        src/decompile.cpp
    PUBLIC_DEPS th::container
)
