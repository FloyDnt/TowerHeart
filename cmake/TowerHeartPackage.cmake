# Install rules of the distribution archive. scripts/package.ps1 runs them
# through CPack; `cmake --install <build> --config Release --prefix <dir>`
# gives the same folder.

function(th_configure_packaging)
    if(NOT WIN32)
        return()
    endif()

    if(TARGET th_cli)
        install(TARGETS th_cli RUNTIME DESTINATION .)
    endif()
    if(TARGET th_app)
        install(TARGETS th_app RUNTIME DESTINATION .)
    endif()

    install(FILES LICENSE THIRD_PARTY.md README.md DESTINATION .)
    # the pages of the guide, which thcli also carries baked in
    install(DIRECTORY guide/ DESTINATION guide FILES_MATCHING PATTERN "*.md")
    # the documentation and the pictures it and README.md show
    install(DIRECTORY doc/ DESTINATION doc FILES_MATCHING PATTERN "*.md")
    install(DIRECTORY media/ DESTINATION media FILES_MATCHING PATTERN "*.png")
    # The LGPL v3 of Qt with the GPL v3 it builds on, and the notices of the code Qt bundles
    install(FILES licenses/LGPL-3.0.txt licenses/GPL-3.0.txt licenses/Qt-third-party-notices.txt
        licenses/Lua-5.0.3.txt DESTINATION licenses)
    # The text of every licence the notices name by an SPDX identifier, the LGPL 2.1 of the FFmpeg DLLs of Qt
    # among them, which the archive carries whether or not the build has the video feature
    install(DIRECTORY licenses/spdx/ DESTINATION licenses/spdx FILES_MATCHING PATTERN "*.txt")

    # The Microsoft C++ runtime, next to the executables, so a machine without
    # the redistributable still starts them.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
    set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
    include(InstallRequiredSystemLibraries)

    # Licence texts of the vcpkg packages that end up in the binaries.
    if(DEFINED _VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_vcpkg_prefix "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        set(_ports glm glad nlohmann-json stb cxxopts minimp3 drlibs)
        if(TH_WITH_FFMPEG)
            list(APPEND _ports ffmpeg)
        endif()
        foreach(_port IN LISTS _ports)
            if(EXISTS "${_vcpkg_prefix}/share/${_port}/copyright")
                install(FILES "${_vcpkg_prefix}/share/${_port}/copyright"
                    DESTINATION licenses RENAME "${_port}.txt")
            else()
                message(WARNING "TowerHeart: no copyright file for the port ${_port}")
            endif()
        endforeach()

        if(TH_WITH_FFMPEG)
            file(GLOB _ffmpeg_dlls "${_vcpkg_prefix}/bin/avcodec-*.dll" "${_vcpkg_prefix}/bin/avformat-*.dll"
                "${_vcpkg_prefix}/bin/avutil-*.dll" "${_vcpkg_prefix}/bin/swscale-*.dll"
                "${_vcpkg_prefix}/bin/swresample-*.dll")
            install(FILES ${_ffmpeg_dlls} DESTINATION .)
        endif()
    endif()

    # Qt: platform and image plugins, multimedia backend, the DLLs the
    # executable needs. The D3D and DXC compilers serve a Direct3D backend the
    # application does not use.
    if(TARGET th_app AND TARGET Qt6::windeployqt)
        get_target_property(_windeployqt Qt6::windeployqt IMPORTED_LOCATION)
        install(CODE "
            execute_process(
                COMMAND \"${_windeployqt}\" --no-translations --no-compiler-runtime --no-opengl-sw
                        --no-system-d3d-compiler --no-system-dxc-compiler
                        \"\${CMAKE_INSTALL_PREFIX}/TowerHeart.exe\"
                RESULT_VARIABLE _deploy_result)
            if(NOT _deploy_result EQUAL 0)
                message(FATAL_ERROR \"windeployqt failed (\${_deploy_result})\")
            endif()
        ")
    endif()
endfunction()
