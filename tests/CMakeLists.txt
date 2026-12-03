add_executable(th_tests
    unit/byte_reader_tests.cpp
    unit/mapped_file_tests.cpp
    unit/list_tests.cpp
    unit/list_builder_tests.cpp
    unit/pack_tests.cpp
    unit/pack_cache_tests.cpp
    unit/packed_pack_tests.cpp
    unit/writer_tests.cpp
    unit/edit_tests.cpp
    unit/edit_sessions_tests.cpp
    unit/outliner_tree_tests.cpp
    unit/system_tables_tests.cpp
    unit/quest_tree_tests.cpp
    unit/quest_edit_tests.cpp
    unit/map_ids_tests.cpp
    unit/entity_record_tests.cpp
    unit/light_record_tests.cpp
    unit/job_system_tests.cpp
    unit/job_registry_tests.cpp
    unit/key_layout_tests.cpp
    unit/layout_state_tests.cpp
    unit/switches_tests.cpp
    unit/cli_dispatch_tests.cpp
    unit/cli_description_tests.cpp
    unit/cli_call_tests.cpp
    unit/cli_form_tests.cpp
    unit/cli_json_tests.cpp
    unit/cli_write_tests.cpp
    unit/cli_read_tests.cpp
    unit/cli_manifest_tests.cpp
    unit/cli_commands_tests.cpp
    unit/cli_quests_tests.cpp
    unit/cli_child_tests.cpp
    unit/cli_serve_tools_tests.cpp
    unit/cli_serve_line_tests.cpp
    unit/cli_serve_tests.cpp
    unit/cli_fence_tests.cpp
    unit/cli_guide_tests.cpp
    unit/fence_tests.cpp
    unit/shortcut_table_tests.cpp
    unit/console_log_tests.cpp
    unit/app_settings_tests.cpp
    unit/toast_queue_tests.cpp
    unit/window_title_tests.cpp
    unit/document_tabs_tests.cpp
    unit/scene_keeper_tests.cpp
    unit/kept_scene_tests.cpp
    unit/document_state_tests.cpp
    unit/template_drop_tests.cpp
    unit/camera_marks_tests.cpp
    unit/frame_times_tests.cpp
    unit/json_tests.cpp
    unit/encoding_tests.cpp
    unit/lab_tests.cpp
    unit/schema_tests.cpp
    unit/catalog_cache_tests.cpp
    unit/catalog_kinds_tests.cpp
    unit/game_files_tests.cpp
    unit/mesh_tests.cpp
    unit/bvh_tests.cpp
    unit/model_tests.cpp
    unit/cross_pack_tests.cpp
    unit/material_tests.cpp
    unit/image_tests.cpp
    unit/skeleton_tests.cpp
    unit/animation_tests.cpp
    unit/animation_index_tests.cpp
    unit/audio_tests.cpp
    unit/video_tests.cpp
    unit/template_index_tests.cpp
    unit/template_states_tests.cpp
    unit/prop_states_research_tests.cpp
    unit/piece_box_research_tests.cpp
    unit/save_slot_tests.cpp
    unit/meta_ints_tests.cpp
    unit/map_stage_edit_tests.cpp
    unit/map_view_ask_tests.cpp
    unit/map_stage_tests.cpp
    unit/map_states_tests.cpp
    unit/map_layers_tests.cpp
    unit/point_lights_tests.cpp
    unit/raw_leaf_tests.cpp
    unit/map_cutscene_tests.cpp
    unit/cutscene_view_tests.cpp
    unit/cutscene_clock_tests.cpp
    unit/map_cells_tests.cpp
    unit/map_water_tests.cpp
    unit/map_report_tests.cpp
    unit/lua50_tests.cpp
    unit/script_places_tests.cpp
    unit/quest_research_tests.cpp
    unit/condition_research_tests.cpp
    unit/script_walk_research_tests.cpp
    unit/quest_links_tests.cpp
    unit/script_edit_tests.cpp
    unit/texture_encode_tests.cpp
    unit/texture_edit_tests.cpp
    unit/texture_census_tests.cpp
    unit/texture_forms_research_tests.cpp
    unit/texture_forms_tests.cpp
    unit/picture_edit_tests.cpp
    unit/texture_session_tests.cpp
    unit/moved_pack_tests.cpp
    unit/cli_texture_forms_tests.cpp
    unit/texture_measure_tests.cpp
    unit/texture_replace_tests.cpp
    unit/slot_choice_tests.cpp
    unit/picture_follow_tests.cpp
    unit/shader_tests.cpp
    unit/shader_disasm_tests.cpp
    unit/effect_tests.cpp
    unit/action_tests.cpp
    unit/system_pack_tests.cpp
    unit/layout_tests.cpp
    unit/interface_research_tests.cpp
    unit/interface_walk_tests.cpp
    unit/window_view_tests.cpp
    unit/window_edit_tests.cpp
    unit/sprite_sheet_tests.cpp
    unit/material_class_tests.cpp
    unit/lua_decompile_tests.cpp
    unit/script_index_tests.cpp
    unit/script_calls_tests.cpp
    unit/call_sites_tests.cpp
    unit/xml_format_tests.cpp
    unit/icons_tests.cpp
    unit/localization_tests.cpp
    unit/text_tests.cpp
    unit/text_edit_tests.cpp
    unit/golden_tests.cpp
    unit/pipeline_tests.cpp
    unit/log_tests.cpp
    unit/paths_tests.cpp
    unit/project_tests.cpp
    unit/texture_frame_tests.cpp
    unit/waveform_tests.cpp
    unit/video_stream_tests.cpp
    unit/material_view_tests.cpp
    unit/dialogue_tests.cpp
    unit/export_tests.cpp
    unit/export_preset_tests.cpp
    unit/image_export_tests.cpp
    unit/audio_export_tests.cpp
    unit/video_export_tests.cpp
    unit/model_export_tests.cpp
    unit/material_export_tests.cpp
    unit/obj_export_tests.cpp
    unit/pack_scripts_tests.cpp
    unit/script_export_tests.cpp
    unit/text_export_tests.cpp
    unit/fuzz.cpp
    unit/fuzz_tests.cpp
    unit/gltf_reader.cpp
    unit/obj_reader.cpp
    unit/test_env.cpp
    unit/stb_image_impl.cpp
    # free of Qt on purpose, so they are tested straight from the application sources
    ${CMAKE_SOURCE_DIR}/src/app/src/job_registry.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/key_layout.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/layout_state.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/switches.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/shortcut_table.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/console_log.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/catalog_status.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/window_title.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/document_tabs.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/document_state.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/app_settings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/toast_queue.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/template_drop.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/camera_marks.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/frame_times.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/texture_frame.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/texture_replace.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/slot_choice.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/picture_follow.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/scene_keeper.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/material_view.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/waveform.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/video_stream.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/dialogue_index.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/xml_block.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/xml_format.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/edit_sessions.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/outliner_tree.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/system_tables.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/quest_tree.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/window_view.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/window_read.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/window_edit.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/quest_edit.cpp
    ${CMAKE_SOURCE_DIR}/src/app/src/cell_text.cpp
)
target_link_libraries(th_tests PRIVATE th::options th::project th::export th::lab th::map th::geometry th::image th::audio th::video th::script th::shader th::effect th::text th::interface th::save th_cli_commands Catch2::Catch2WithMain)
target_include_directories(th_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/app/src)

# Tests of the renderer: the [gl] ones skip themselves at run time when the
# machine cannot create an OpenGL 4.5 context, the playback controller needs no
# context at all. glad comes along so a test can read pipeline state back; it is
# one static copy in the executable, loaded by the renderer.
if(TH_HAVE_RENDER)
    target_sources(th_tests PRIVATE unit/render_tests.cpp unit/kept_memory_tests.cpp unit/sprite_render_tests.cpp unit/material_shots_tests.cpp unit/mesh_volumes_tests.cpp unit/helper_box_tests.cpp unit/map_export_tests.cpp unit/map_scene_tests.cpp unit/map_objects_tests.cpp unit/map_markers_tests.cpp unit/map_links_tests.cpp unit/map_calls_tests.cpp unit/map_pick_tests.cpp unit/map_drag_tests.cpp unit/map_gizmo_tests.cpp unit/gizmo_anchor_tests.cpp unit/map_select_tests.cpp unit/map_perf_tests.cpp unit/environment_tests.cpp unit/playback_tests.cpp)
    target_link_libraries(th_tests PRIVATE th::render glad::glad)
endif()
# The reader the written pictures are checked with; the writer under test is a
# different library, so a file that comes back is a file a stranger can open.
find_path(TH_STB_IMAGE_INCLUDE_DIR NAMES stb_image.h REQUIRED)
target_include_directories(th_tests SYSTEM PRIVATE ${TH_STB_IMAGE_INCLUDE_DIR})
if(MSVC)
    set_source_files_properties(unit/stb_image_impl.cpp PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties(unit/stb_image_impl.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()

target_compile_definitions(th_tests PRIVATE TH_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_compile_definitions(th_tests PRIVATE TH_APP_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/src/app/resources")
target_compile_definitions(th_tests PRIVATE TH_GUIDE_DIR="${CMAKE_SOURCE_DIR}/guide")
set_target_properties(th_tests PROPERTIES FOLDER "Tests")

include(Catch)
catch_discover_tests(th_tests)
