th_add_library(th_export
    FOLDER "Export"
    HEADERS
        include/th/export/exporter.hpp
        include/th/export/gltf_writer.hpp
    SOURCES
        src/exporter.cpp
        src/gltf_writer.cpp
    PUBLIC_DEPS th::geometry th::image th::map th::audio th::video th::script th::text
)
