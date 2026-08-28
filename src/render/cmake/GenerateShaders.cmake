# Embeds GLSL sources as raw string constants so Release builds carry them in
# the binary with no run-time dependency on shaders/*.vert|*.frag.
#
# Invoked at build time as a custom command:
#   cmake -DOUT=<header> -DFILES="<a>;<b>;..." -P GenerateShaders.cmake
#
# Each input file becomes th::render::shaders::k<Name><Vertex|Fragment>, the
# name built from the file stem (mesh.vert -> kMeshVertex, outline.frag ->
# kOutlineFragment).

if(NOT DEFINED OUT OR NOT DEFINED FILES)
    message(FATAL_ERROR "GenerateShaders.cmake needs -DOUT=<header> -DFILES=<a;b;...>")
endif()

set(body "#pragma once\n\n// Generated from src/render/shaders/*.vert|*.frag by GenerateShaders.cmake - do not edit.\nnamespace th::render::shaders {\n\n")

foreach(source ${FILES})
    get_filename_component(stem "${source}" NAME_WE)
    get_filename_component(ext "${source}" EXT)
    if(ext STREQUAL ".vert")
        set(suffix "Vertex")
    elseif(ext STREQUAL ".frag")
        set(suffix "Fragment")
    else()
        message(FATAL_ERROR "GenerateShaders.cmake: unknown shader extension in ${source}")
    endif()

    string(SUBSTRING "${stem}" 0 1 head)
    string(TOUPPER "${head}" head)
    string(SUBSTRING "${stem}" 1 -1 tail)
    set(name "k${head}${tail}${suffix}")

    file(READ "${source}" glsl)
    string(APPEND body "inline constexpr const char* ${name} = R\"GLSL(${glsl})GLSL\";\n\n")
endforeach()

string(APPEND body "} // namespace th::render::shaders\n")

file(WRITE "${OUT}" "${body}")
