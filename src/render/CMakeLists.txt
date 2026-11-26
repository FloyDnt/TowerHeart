set(TH_RENDER_SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(TH_RENDER_SHADER_FILES
    ${TH_RENDER_SHADER_DIR}/mesh.vert
    ${TH_RENDER_SHADER_DIR}/mesh.frag
    ${TH_RENDER_SHADER_DIR}/pick.frag
    ${TH_RENDER_SHADER_DIR}/outline.frag
    ${TH_RENDER_SHADER_DIR}/line.vert
    ${TH_RENDER_SHADER_DIR}/line.frag
    ${TH_RENDER_SHADER_DIR}/sky.vert
    ${TH_RENDER_SHADER_DIR}/sky.frag
)
set(TH_RENDER_SHADER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/shaders_embedded.hpp)

# Built-in GLSL: shaders/*.vert|*.frag stay editable files, but the binary
# never needs them at run time - this step bakes their current text into a
# header (see cmake/GenerateShaders.cmake). Editing a shader reruns it.
add_custom_command(
    OUTPUT ${TH_RENDER_SHADER_HEADER}
    COMMAND ${CMAKE_COMMAND}
            "-DOUT=${TH_RENDER_SHADER_HEADER}"
            "-DFILES=${TH_RENDER_SHADER_FILES}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateShaders.cmake"
    DEPENDS ${TH_RENDER_SHADER_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateShaders.cmake"
    COMMENT "th_render: embedding shaders/*.vert|*.frag"
    VERBATIM
)

th_add_library(th_render
    FOLDER "Render"
    HEADERS
        include/th/render/camera.hpp
        include/th/render/gpu_resources.hpp
        include/th/render/map_calls.hpp
        include/th/render/map_drag.hpp
        include/th/render/map_edit.hpp
        include/th/render/map_filter.hpp
        include/th/render/map_gizmo.hpp
        include/th/render/map_links.hpp
        include/th/render/map_markers.hpp
        include/th/render/map_objects.hpp
        include/th/render/map_scene.hpp
        include/th/render/map_select.hpp
        include/th/render/map_zones.hpp
        include/th/render/model_scene.hpp
        include/th/render/offscreen.hpp
        include/th/render/playback.hpp
        include/th/render/point_lights.hpp
        include/th/render/scene.hpp
        include/th/render/renderer.hpp
        include/th/render/thumbnail.hpp
    SOURCES
        src/camera.cpp
        src/gpu_resources.cpp
        src/map_calls.cpp
        src/map_drag.cpp
        src/map_edit.cpp
        src/map_filter.cpp
        src/map_gizmo.cpp
        src/map_links.cpp
        src/map_markers.cpp
        src/map_objects.cpp
        src/map_select.cpp
        src/map_scene.cpp
        src/map_zones.cpp
        src/model_scene.cpp
        src/offscreen.cpp
        src/playback.cpp
        src/point_lights.cpp
        src/scene.cpp
        src/scene_bytes.cpp
        src/renderer.cpp
        src/thumbnail.cpp
    PUBLIC_DEPS th::geometry th::image th::map glm::glm
    PRIVATE_DEPS glad::glad opengl32
)

target_sources(th_render PRIVATE ${TH_RENDER_SHADER_HEADER})
target_include_directories(th_render PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# Debug alone gets to read shaders/*.vert|*.frag back at run time
# (Renderer::reloadChangedShaders); Release has no path to them.
target_compile_definitions(th_render PRIVATE
    $<$<CONFIG:Debug>:TH_SHADER_SOURCE_DIR="${TH_RENDER_SHADER_DIR}">)

if(MSVC)
    target_compile_definitions(th_render PUBLIC GLM_FORCE_SILENT_WARNINGS)
endif()
target_compile_definitions(th_render PUBLIC GLM_ENABLE_EXPERIMENTAL)
