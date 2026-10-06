th_add_executable(th_cli
    FOLDER "Apps"
    OUTPUT_NAME thcli
    SOURCES
        src/main.cpp
        src/commands.hpp
        src/commands.cpp
    DEPS th::project th::export th::lab th::geometry th::map th::image th::video th::script th::shader th::effect th::audio th::text th::interface
)

target_link_libraries(th_cli PRIVATE cxxopts::cxxopts)

if(WIN32)
    target_link_libraries(th_cli PRIVATE shell32)
endif()
