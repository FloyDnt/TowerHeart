th_add_executable(th_cli
    FOLDER "Apps"
    OUTPUT_NAME thcli
    SOURCES
        src/main.cpp
        src/commands.hpp
        src/commands.cpp
        src/map_report.hpp
        src/map_report.cpp
    DEPS th::project th::export th::geometry th::map th::image th::video th::script th::audio th::text
)

target_link_libraries(th_cli PRIVATE cxxopts::cxxopts)

if(WIN32)
    target_link_libraries(th_cli PRIVATE shell32)
endif()
