add_executable(th_tests
    unit/byte_reader_tests.cpp
    unit/list_tests.cpp
    unit/list_builder_tests.cpp
    unit/pack_tests.cpp
    unit/pack_cache_tests.cpp
    unit/job_system_tests.cpp
    unit/json_tests.cpp
    unit/catalog_cache_tests.cpp
    unit/game_files_tests.cpp
    unit/log_tests.cpp
    unit/paths_tests.cpp
)
target_link_libraries(th_tests PRIVATE th::options th::project th::map Catch2::Catch2WithMain)
set_target_properties(th_tests PROPERTIES FOLDER "Tests")

include(Catch)
catch_discover_tests(th_tests)
