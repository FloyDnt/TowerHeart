th_add_library(th_render
    FOLDER "Render"
    HEADERS
        include/th/render/camera.hpp
        include/th/render/gpu_resources.hpp
        include/th/render/offscreen.hpp
        include/th/render/scene.hpp
        include/th/render/renderer.hpp
    SOURCES
        src/camera.cpp
        src/gpu_resources.cpp
        src/offscreen.cpp
        src/scene.cpp
        src/renderer.cpp
        src/shaders.hpp
    PUBLIC_DEPS th::geometry th::image glm::glm
    PRIVATE_DEPS glad::glad opengl32
)

if(MSVC)
    target_compile_definitions(th_render PUBLIC GLM_FORCE_SILENT_WARNINGS)
endif()
target_compile_definitions(th_render PUBLIC GLM_ENABLE_EXPERIMENTAL)
