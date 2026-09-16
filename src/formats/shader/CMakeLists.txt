th_add_library(th_shader
    FOLDER "Formats"
    HEADERS
        include/th/shader/shader.hpp
    SOURCES
        src/bytecode.cpp
        src/disassemble.cpp
        src/include_text.cpp
        src/shader.cpp
    PUBLIC_DEPS th::container
)
