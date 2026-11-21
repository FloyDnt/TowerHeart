th_add_library(th_image
    FOLDER "Formats"
    HEADERS
        include/th/image/image.hpp
        include/th/image/dds.hpp
        include/th/image/encode.hpp
        include/th/image/png.hpp
        include/th/image/loader.hpp
        include/th/image/zlib.hpp
    SOURCES
        src/image.cpp
        src/colour565.hpp
        src/dds.cpp
        src/encode.cpp
        src/loader.cpp
        src/stb_codecs.hpp
        src/codec_stb.cpp
        src/zlib.cpp
    PUBLIC_DEPS th::container
)

# The PNG reader, the DXT block encoder and the resizer a texture edit needs
# are single header libraries of the stb package: one source compiles them,
# with warnings off, upstream code being kept exactly as released.
find_path(TH_STB_INCLUDE_DIR NAMES stb_image.h stb_dxt.h stb_image_resize2.h REQUIRED)
target_include_directories(th_image SYSTEM PRIVATE ${TH_STB_INCLUDE_DIR})
if(MSVC)
    set_source_files_properties(src/codec_stb.cpp PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties(src/codec_stb.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()

# The PNG writer is a single header library, so there is no package config to
# find, only its header. Without it the library still builds: pictures are read
# and written as DDS and TGA, and asking for a PNG reports that it is not in
# the binary.
find_path(TH_STB_IMAGE_WRITE_INCLUDE_DIR NAMES stb_image_write.h)

if(TH_STB_IMAGE_WRITE_INCLUDE_DIR)
    target_sources(th_image PRIVATE src/codec_png.cpp)
    target_include_directories(th_image SYSTEM PRIVATE ${TH_STB_IMAGE_WRITE_INCLUDE_DIR})
    # upstream code is kept exactly as released, so it is compiled quietly
    if(MSVC)
        set_source_files_properties(src/codec_png.cpp PROPERTIES COMPILE_OPTIONS "/W0")
    else()
        set_source_files_properties(src/codec_png.cpp PROPERTIES COMPILE_OPTIONS "-w")
    endif()
else()
    target_sources(th_image PRIVATE src/codec_png_absent.cpp)
    message(STATUS "TowerHeart: PNG writing skipped (stb_image_write.h not found)")
endif()
