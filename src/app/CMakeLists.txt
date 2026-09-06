set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

qt_standard_project_setup()

th_add_executable(th_app
    FOLDER "Apps"
    OUTPUT_NAME TowerHeart
    WIN32_GUI
    SOURCES
        src/main.cpp
        src/app_context.hpp
        src/app_context.cpp
        src/job_registry.hpp
        src/job_registry.cpp
        src/launcher_window.hpp
        src/launcher_window.cpp
        src/main_window.hpp
        src/main_window.cpp
        src/viewport_widget.hpp
        src/viewport_widget.cpp
        src/material_view.hpp
        src/material_view.cpp
        src/texture_frame.hpp
        src/texture_frame.cpp
        src/texture_view.hpp
        src/texture_view.cpp
        src/texture_document.hpp
        src/texture_document.cpp
        src/localization_document.hpp
        src/localization_document.cpp
        src/quest_document.hpp
        src/quest_document.cpp
        src/script_mentions.hpp
        src/script_mentions.cpp
        src/lua_highlighter.hpp
        src/lua_highlighter.cpp
        src/script_document.hpp
        src/script_document.cpp
        src/xml_block.hpp
        src/xml_block.cpp
        src/xml_format.hpp
        src/xml_format.cpp
        src/xml_highlighter.hpp
        src/xml_highlighter.cpp
        src/xml_document.hpp
        src/xml_document.cpp
        src/thumbnail_provider.hpp
        src/thumbnail_provider.cpp
        src/theme.hpp
        src/theme.cpp
        panels/asset_browser.hpp
        panels/asset_browser.cpp
        panels/content_tree.hpp
        panels/content_tree.cpp
        panels/inspector.hpp
        panels/inspector.cpp
        panels/console_panel.hpp
        panels/console_panel.cpp
        panels/jobs_panel.hpp
        panels/jobs_panel.cpp
        panels/map_panel.hpp
        panels/map_panel.cpp
        panels/timeline_panel.hpp
        panels/timeline_panel.cpp
        resources/app.qrc
    DEPS th::project th::render th::map th::image th::script th::text Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets
)

target_include_directories(th_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# keep the Qt runtime next to the executable for local runs
if(WIN32 AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET th_app POST_BUILD
        COMMAND Qt6::windeployqt --no-translations --no-system-d3d-compiler "$<TARGET_FILE:th_app>"
        COMMENT "Deploying Qt next to TowerHeart.exe")
endif()
