configure_file(include/th/core/version.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/th/core/version.hpp @ONLY)

th_add_library(th_core
    FOLDER "Core"
    HEADERS
        include/th/core/types.hpp
        include/th/core/result.hpp
        include/th/core/byte_reader.hpp
        include/th/core/byte_writer.hpp
        include/th/core/log.hpp
        include/th/core/file.hpp
        include/th/core/fence.hpp
        include/th/core/mapped_file.hpp
        include/th/core/content_root.hpp
        include/th/core/job_system.hpp
        include/th/core/strings.hpp
        include/th/core/json.hpp
        include/th/core/asset.hpp
    SOURCES
        src/byte_reader.cpp
        src/log.cpp
        src/file.cpp
        src/fence.cpp
        src/mapped_file.cpp
        src/content_root.cpp
        src/job_system.cpp
        src/strings.cpp
        src/json.cpp
        src/asset.cpp
)

target_include_directories(th_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)
