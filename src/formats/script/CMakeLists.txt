th_add_library(th_script
    FOLDER "Formats"
    HEADERS
        include/th/script/call_sites.hpp
        include/th/script/compile.hpp
        include/th/script/lua50.hpp
        include/th/script/reach.hpp
    SOURCES
        src/call_sites.cpp
        src/compile.cpp
        src/lua_game_config.h
        src/lua50.cpp
        src/disassemble.cpp
        src/decompile.cpp
        src/reach.cpp
    PUBLIC_DEPS th::container
    PRIVATE_DEPS lua50
)

# The vendored compiler takes its number parsing from lua_game_config.h, which
# rounds numerals through float the way the compiler of the game did.
target_compile_definitions(lua50 PRIVATE "LUA_USER_H=\"lua_game_config.h\"")
target_include_directories(lua50 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
