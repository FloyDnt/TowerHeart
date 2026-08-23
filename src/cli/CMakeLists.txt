th_add_executable(th_cli
    FOLDER "Apps"
    OUTPUT_NAME thcli
    SOURCES
        src/main.cpp
        src/commands.hpp
        src/commands.cpp
    DEPS th::project th::map th::image th::video th::script
)
