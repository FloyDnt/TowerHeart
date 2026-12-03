# The pages of the guide are baked into the commands when they are built: the
# tool reads no file of its own at run time. A page added to guide/ is taken at
# the next configure.
file(GLOB TH_GUIDE_PAGES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/guide/*.md)
set(TH_GUIDE_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/guide_baked.hpp)
add_custom_command(
    OUTPUT ${TH_GUIDE_HEADER}
    COMMAND ${CMAKE_COMMAND}
            "-DOUT=${TH_GUIDE_HEADER}"
            "-DFILES=${TH_GUIDE_PAGES}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BakeGuide.cmake"
    DEPENDS ${TH_GUIDE_PAGES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BakeGuide.cmake"
    COMMENT "th_cli_commands: baking guide/*.md"
    VERBATIM
)

# The commands are a library of their own so the tests reach the dispatch table;
# the executable is main() over it.
add_library(th_cli_commands STATIC
    src/cli_common.hpp
    src/cli_common.cpp
    src/child_line.hpp
    src/child_line.cpp
    src/args.cpp
    src/commands.hpp
    src/commands.cpp
    src/description.hpp
    src/description.cpp
    src/forms.cpp
    src/guide_pages.hpp
    src/guide_pages.cpp
    ${TH_GUIDE_HEADER}
    src/help.cpp
    src/manifest.cpp
    src/reply.cpp
    src/serve_tools.hpp
    src/serve_tools.cpp
    src/serve_brief.hpp
    src/serve_brief.cpp
    src/serve_line.hpp
    src/serve_line.cpp
    src/protocol_server.hpp
    src/protocol_server.cpp
    src/commands/action.cpp
    src/commands/catalog.cpp
    src/commands/cutscene.cpp
    src/commands/dump.cpp
    src/commands/effect.cpp
    src/commands/export.cpp
    src/commands/extract.cpp
    src/commands/guide.cpp
    src/commands/info.cpp
    src/commands/lab.cpp
    src/commands/lab_edit.hpp
    src/commands/lab_edit.cpp
    src/commands/layout.cpp
    src/commands/map.cpp
    src/commands/mod.cpp
    src/commands/model.cpp
    src/commands/quests.cpp
    src/commands/scan.cpp
    src/commands/serve.cpp
    src/commands/script.cpp
    src/commands/shader.cpp
    src/commands/sound.cpp
    src/commands/text.cpp
    src/commands/texture.cpp
    src/commands/material.cpp
    src/commands/video.cpp
)
target_include_directories(th_cli_commands PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(th_cli_commands PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(th_cli_commands
    PUBLIC th::options th::project th::export th::lab th::geometry th::map th::image th::video th::script th::shader
           th::effect th::audio th::text th::interface th::save
    PRIVATE cxxopts::cxxopts)
set_target_properties(th_cli_commands PROPERTIES FOLDER "Apps")

th_add_executable(th_cli
    FOLDER "Apps"
    OUTPUT_NAME thcli
    SOURCES
        src/main.cpp
    DEPS th_cli_commands
)

if(WIN32)
    target_link_libraries(th_cli PRIVATE shell32)
endif()
