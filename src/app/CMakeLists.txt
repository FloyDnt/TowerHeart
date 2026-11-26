set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

qt_standard_project_setup()

# the sound player writes to a QAudioSink; without the multimedia module the
# stub output is built instead and playback reports that it is not in the binary
find_package(Qt6 COMPONENTS Multimedia QUIET)
if(Qt6Multimedia_FOUND)
    set(TH_SOUND_OUTPUT src/sound_output.cpp)
else()
    set(TH_SOUND_OUTPUT src/sound_output_absent.cpp)
    message(STATUS "TowerHeart: sound playback skipped (Qt Multimedia not found)")
endif()

th_add_executable(th_app
    FOLDER "Apps"
    OUTPUT_NAME TowerHeart
    WIN32_GUI
    SOURCES
        src/main.cpp
        src/switches.hpp
        src/switches.cpp
        src/app_context.hpp
        src/app_context.cpp
        src/jobs_part.hpp
        src/jobs_part.cpp
        src/project_part.hpp
        src/project_part.cpp
        src/edits_part.hpp
        src/edits_part.cpp
        src/model_part.hpp
        src/model_part.cpp
        src/media_part.hpp
        src/media_part.cpp
        src/source_part.hpp
        src/source_part.cpp
        src/text_part.hpp
        src/text_part.cpp
        src/map_part.hpp
        src/map_part.cpp
        src/map_view_ask.hpp
        src/scene_keeper.hpp
        src/scene_keeper.cpp
        src/map_interaction.hpp
        src/map_interaction.cpp
        src/cutscene_part.hpp
        src/cutscene_part.cpp
        src/exports_part.hpp
        src/exports_part.cpp
        src/edit_sessions.hpp
        src/edit_sessions.cpp
        src/outliner_tree.hpp
        src/outliner_tree.cpp
        src/system_tables.hpp
        src/system_tables.cpp
        src/tables_document.hpp
        src/tables_document.cpp
        src/cell_text.hpp
        src/cell_text.cpp
        src/edit_history.hpp
        src/edit_history.cpp
        src/export_action.hpp
        src/export_action.cpp
        src/job_registry.hpp
        src/job_registry.cpp
        src/launcher_window.hpp
        src/launcher_window.cpp
        src/key_layout.hpp
        src/key_layout.cpp
        src/layout_state.hpp
        src/layout_state.cpp
        src/console_log.hpp
        src/console_log.cpp
        src/catalog_status.hpp
        src/catalog_status.cpp
        src/window_title.hpp
        src/window_title.cpp
        src/document_tabs.hpp
        src/document_tabs.cpp
        src/document_state.hpp
        src/document_state.cpp
        src/toast_queue.hpp
        src/toast_queue.cpp
        src/toast_stack.hpp
        src/toast_stack.cpp
        src/app_settings.hpp
        src/app_settings.cpp
        src/settings_dialog.hpp
        src/settings_dialog.cpp
        src/add_entity_dialog.hpp
        src/add_entity_dialog.cpp
        src/template_drag.hpp
        src/template_drag.cpp
        src/picture_follow.hpp
        src/picture_follow.cpp
        src/texture_replace.hpp
        src/texture_replace.cpp
        src/texture_replace_dialog.hpp
        src/texture_replace_dialog.cpp
        src/slot_choice.hpp
        src/slot_choice.cpp
        src/slot_dialog.hpp
        src/slot_dialog.cpp
        src/template_drop.hpp
        src/template_drop.cpp
        src/camera_marks.hpp
        src/camera_marks.cpp
        src/frame_times.hpp
        src/frame_times.cpp
        src/shortcut_layout.hpp
        src/shortcut_layout.cpp
        src/shortcut_table.hpp
        src/shortcut_table.cpp
        src/shortcuts_dialog.hpp
        src/shortcuts_dialog.cpp
        src/tooltip_audit.hpp
        src/tooltip_audit.cpp
        src/kept_audit.hpp
        src/kept_audit.cpp
        src/perf_audit.hpp
        src/perf_audit.cpp
        src/drop_audit.hpp
        src/drop_audit.cpp
        src/main_window.hpp
        src/main_window.cpp
        src/tree_access.hpp
        src/tree_access.cpp
        src/main_window_tabs.cpp
        src/viewport_widget.hpp
        src/viewport_widget.cpp
        src/cutscene_overlay.hpp
        src/cutscene_overlay.cpp
        src/material_view.hpp
        src/material_view.cpp
        src/texture_frame.hpp
        src/texture_frame.cpp
        src/texture_view.hpp
        src/texture_view.cpp
        src/texture_document.hpp
        src/texture_document.cpp
        src/waveform.hpp
        src/waveform.cpp
        src/waveform_view.hpp
        src/waveform_view.cpp
        src/dialogue_index.hpp
        src/dialogue_index.cpp
        src/sound_output.hpp
        ${TH_SOUND_OUTPUT}
        src/sound_player.hpp
        src/sound_player.cpp
        src/sound_document.hpp
        src/sound_document.cpp
        src/video_stream.hpp
        src/video_stream.cpp
        src/video_view.hpp
        src/video_view.cpp
        src/video_player.hpp
        src/video_player.cpp
        src/video_document.hpp
        src/video_document.cpp
        src/localization_document.hpp
        src/localization_document.cpp
        src/quest_document.hpp
        src/quest_document.cpp
        src/quest_tree.hpp
        src/quest_tree.cpp
        src/window_view.hpp
        src/window_view.cpp
        src/window_read.cpp
        src/window_edit.hpp
        src/window_edit.cpp
        src/window_editing.cpp
        src/window_part.hpp
        src/window_part.cpp
        src/window_document.hpp
        src/window_document.cpp
        src/window_canvas.cpp
        src/quest_edit.hpp
        src/quest_edit.cpp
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
        src/hex_view.hpp
        src/hex_view.cpp
        src/lab_document.hpp
        src/lab_document.cpp
        src/thumbnail_provider.hpp
        src/thumbnail_provider.cpp
        src/theme.hpp
        src/theme.cpp
        src/icons.hpp
        src/icons.cpp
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
        panels/outliner_panel.hpp
        panels/outliner_panel.cpp
        panels/cutscene_panel.hpp
        panels/cutscene_panel.cpp
        panels/timeline_panel.hpp
        panels/timeline_panel.cpp
        panels/dialogue_browser.hpp
        panels/dialogue_browser.cpp
        panels/dock_scroll_area.hpp
        panels/dock_scroll_area.cpp
        resources/app.qrc
    DEPS th::project th::export th::lab th::render th::map th::image th::audio th::video th::script th::text th::effect th::interface th::save Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets
)

if(Qt6Multimedia_FOUND)
    target_link_libraries(th_app PRIVATE Qt6::Multimedia)
endif()

# the counter of the video memory of the process (--audit tabs)
if(WIN32)
    target_link_libraries(th_app PRIVATE pdh)
endif()

target_include_directories(th_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# keep the Qt runtime next to the executable for local runs
if(WIN32 AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET th_app POST_BUILD
        COMMAND Qt6::windeployqt --no-translations --no-system-d3d-compiler "$<TARGET_FILE:th_app>"
        COMMENT "Deploying Qt next to TowerHeart.exe")
endif()
