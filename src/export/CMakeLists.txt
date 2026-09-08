th_add_library(th_export
    FOLDER "Export"
    HEADERS
        include/th/export/exporter.hpp
        include/th/export/export_job.hpp
        include/th/export/raw_exporter.hpp
        include/th/export/image_exporter.hpp
        include/th/export/model_exporter.hpp
        include/th/export/script_exporter.hpp
        include/th/export/sound_exporter.hpp
        include/th/export/text_exporter.hpp
        include/th/export/video_exporter.hpp
        include/th/export/gltf_writer.hpp
    SOURCES
        src/exporter.cpp
        src/export_job.cpp
        src/raw_exporter.cpp
        src/image_exporter.cpp
        src/model_exporter.cpp
        src/script_exporter.cpp
        src/sound_exporter.cpp
        src/text_exporter.cpp
        src/video_exporter.cpp
        src/gltf_writer.cpp
    PUBLIC_DEPS th::project th::geometry th::image th::map th::audio th::video th::script th::text
)
