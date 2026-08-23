# Helpers that declare TowerHeart targets with one consistent layout:
#
#   <module>/include/th/<name>/*.hpp   public headers  (#include <th/name/x.hpp>)
#   <module>/src/*.cpp                 implementation
#
# th_add_library(th_core FOLDER Core SOURCES ... HEADERS ... PUBLIC_DEPS ... PRIVATE_DEPS ...)
# th_add_executable(th_cli FOLDER Apps OUTPUT_NAME thcli SOURCES ... DEPS ...)

function(th_add_library name)
    cmake_parse_arguments(ARG "" "FOLDER" "SOURCES;HEADERS;PUBLIC_DEPS;PRIVATE_DEPS" ${ARGN})

    add_library(${name} STATIC ${ARG_SOURCES} ${ARG_HEADERS})

    string(REPLACE "th_" "" short_name "${name}")
    add_library(th::${short_name} ALIAS ${name})

    target_include_directories(${name}
        PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

    target_link_libraries(${name}
        PUBLIC  th::options ${ARG_PUBLIC_DEPS}
        PRIVATE ${ARG_PRIVATE_DEPS})

    if(ARG_FOLDER)
        set_target_properties(${name} PROPERTIES FOLDER "${ARG_FOLDER}")
    endif()

    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ARG_SOURCES} ${ARG_HEADERS})
endfunction()

function(th_add_executable name)
    cmake_parse_arguments(ARG "WIN32_GUI" "FOLDER;OUTPUT_NAME" "SOURCES;DEPS" ${ARGN})

    if(ARG_WIN32_GUI)
        add_executable(${name} WIN32 ${ARG_SOURCES})
    else()
        add_executable(${name} ${ARG_SOURCES})
    endif()

    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${name} PRIVATE th::options ${ARG_DEPS})

    if(ARG_OUTPUT_NAME)
        set_target_properties(${name} PROPERTIES OUTPUT_NAME "${ARG_OUTPUT_NAME}")
    endif()
    if(ARG_FOLDER)
        set_target_properties(${name} PROPERTIES FOLDER "${ARG_FOLDER}")
    endif()

    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ARG_SOURCES})
endfunction()
