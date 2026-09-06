# The compiler oracle of the script tests: compiles Lua 5.0 source with the
# vendored Lua 5.0.3 and dumps the byte code in the layout the game stores.
add_library(th_lua_oracle STATIC
    lua_oracle.hpp
    lua_oracle.cpp
)
target_include_directories(th_lua_oracle PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(th_lua_oracle PUBLIC th::core PRIVATE th::options lua50)

# The vendored compiler takes its number parsing from lua_game_config.h, which
# rounds numerals through float the way the compiler of the game did.
target_compile_definitions(lua50 PRIVATE "LUA_USER_H=\"lua_game_config.h\"")
target_include_directories(lua50 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(th_lua_oracle PROPERTIES FOLDER "Tests")
