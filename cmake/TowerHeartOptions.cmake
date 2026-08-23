# Compiler settings shared by every TowerHeart target through the
# th_options interface library.

function(th_configure_options)
    add_library(th_options INTERFACE)
    add_library(th::options ALIAS th_options)

    target_compile_features(th_options INTERFACE cxx_std_20)

    if(MSVC)
        target_compile_options(th_options INTERFACE
            /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /MP /EHsc
            /wd4100   # unreferenced formal parameter: common in interface stubs
        )
        target_compile_definitions(th_options INTERFACE
            _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        if(TH_WARNINGS_AS_ERRORS)
            target_compile_options(th_options INTERFACE /WX)
        endif()
    else()
        target_compile_options(th_options INTERFACE -Wall -Wextra -Wpedantic -Wno-unused-parameter)
        if(TH_WARNINGS_AS_ERRORS)
            target_compile_options(th_options INTERFACE -Werror)
        endif()
    endif()

    target_compile_definitions(th_options INTERFACE
        $<$<CONFIG:Debug>:TH_DEBUG=1>
        TH_VERSION_STRING="${PROJECT_VERSION}")
endfunction()

function(th_print_summary)
    message(STATUS "")
    message(STATUS "TowerHeart ${PROJECT_VERSION}")
    message(STATUS "  generator      : ${CMAKE_GENERATOR}")
    message(STATUS "  compiler       : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
    message(STATUS "  renderer       : ${TH_HAVE_RENDER}")
    message(STATUS "  Qt application : ${Qt6_FOUND}")
    message(STATUS "  CLI            : ${TH_BUILD_CLI}")
    message(STATUS "  tests          : ${Catch2_FOUND}")
    message(STATUS "  FFmpeg video   : ${TH_WITH_FFMPEG}")
    message(STATUS "")
endfunction()
