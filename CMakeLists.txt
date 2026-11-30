cmake_minimum_required(VERSION 3.25)

# FFmpeg sits behind the "video" feature of the vcpkg manifest, so that a build
# that does not ask for video never installs it. The toolchain reads the list
# when project() runs, hence the placement.
if(TH_WITH_FFMPEG AND NOT "video" IN_LIST VCPKG_MANIFEST_FEATURES)
    list(APPEND VCPKG_MANIFEST_FEATURES "video")
endif()

project(TowerHeart
    VERSION 1.0.0
    DESCRIPTION "A tool for Overlord (2007): look at, export and edit the content of an installed copy"
    LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(TowerHeartOptions)
include(TowerHeartTarget)
include(TowerHeartPackage)

# ---------------------------------------------------------------------------
# build options
# ---------------------------------------------------------------------------
option(TH_BUILD_APP      "Build the Qt desktop application (needs Qt 6)"        ON)
option(TH_BUILD_CLI      "Build the command line tool"                          ON)
option(TH_BUILD_RENDER   "Build the OpenGL renderer (needs glad and glm)"       ON)
option(TH_BUILD_TESTS    "Build unit tests (needs Catch2)"                      ON)
option(TH_WITH_FFMPEG    "Enable video decoding through FFmpeg"                 OFF)
option(TH_WARNINGS_AS_ERRORS "Treat compiler warnings as errors"                OFF)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

th_configure_options()

# ---------------------------------------------------------------------------
# optional third-party packages: every subsystem that needs one is skipped
# (with a status line) when the package is not installed, so the core
# libraries and the CLI always build.
# ---------------------------------------------------------------------------
find_package(glm CONFIG QUIET)
find_package(glad CONFIG QUIET)
find_package(Catch2 3 CONFIG QUIET)
if(TH_BUILD_APP)
    find_package(Qt6 COMPONENTS Core Gui Widgets OpenGLWidgets QUIET)
endif()
if(TH_BUILD_CLI)
    find_package(cxxopts CONFIG QUIET)
endif()

set(TH_HAVE_RENDER OFF)
if(TH_BUILD_RENDER AND glm_FOUND AND glad_FOUND)
    set(TH_HAVE_RENDER ON)
endif()

# ---------------------------------------------------------------------------
# modules
# ---------------------------------------------------------------------------
add_subdirectory(src/vendor/lua50)
add_subdirectory(src/core)
add_subdirectory(src/container)
add_subdirectory(src/formats/geometry)
add_subdirectory(src/formats/image)
add_subdirectory(src/formats/map)
add_subdirectory(src/formats/audio)
add_subdirectory(src/formats/video)
add_subdirectory(src/formats/script)
add_subdirectory(src/formats/shader)
add_subdirectory(src/formats/effect)
add_subdirectory(src/formats/text)
add_subdirectory(src/formats/interface)
add_subdirectory(src/formats/save)
add_subdirectory(src/project)
add_subdirectory(src/export)
add_subdirectory(src/lab)

if(TH_HAVE_RENDER)
    add_subdirectory(src/render)
else()
    message(STATUS "TowerHeart: renderer skipped (glm/glad not found)")
endif()

if(TH_BUILD_CLI AND cxxopts_FOUND)
    add_subdirectory(src/cli)
elseif(TH_BUILD_CLI)
    message(STATUS "TowerHeart: CLI skipped (cxxopts not found)")
endif()

if(TH_BUILD_APP AND Qt6_FOUND AND TH_HAVE_RENDER)
    add_subdirectory(src/app)
elseif(TH_BUILD_APP)
    message(STATUS "TowerHeart: Qt application skipped (Qt6 and the renderer are required)")
endif()

if(TH_BUILD_TESTS AND Catch2_FOUND)
    enable_testing()
    add_subdirectory(tests)
elseif(TH_BUILD_TESTS)
    message(STATUS "TowerHeart: tests skipped (Catch2 not found)")
endif()

th_configure_packaging()
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME TowerHeart)
set(CPACK_VERBATIM_VARIABLES ON)
include(CPack)

th_print_summary()
