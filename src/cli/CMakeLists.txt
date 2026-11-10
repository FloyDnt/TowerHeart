th_add_executable(th_cli
    FOLDER "Apps"
    OUTPUT_NAME thcli
    SOURCES
        src/main.cpp
        src/cli_common.hpp
        src/cli_common.cpp
        src/commands.hpp
        src/commands.cpp
        src/commands/action.cpp
        src/commands/catalog.cpp
        src/commands/cutscene.cpp
        src/commands/dump.cpp
        src/commands/effect.cpp
        src/commands/export.cpp
        src/commands/extract.cpp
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
        src/commands/script.cpp
        src/commands/shader.cpp
        src/commands/sound.cpp
        src/commands/text.cpp
        src/commands/texture.cpp
        src/commands/video.cpp
    DEPS th::project th::export th::lab th::geometry th::map th::image th::video th::script th::shader th::effect th::audio th::text th::interface
)

target_link_libraries(th_cli PRIVATE cxxopts::cxxopts)

if(WIN32)
    target_link_libraries(th_cli PRIVATE shell32)
endif()
