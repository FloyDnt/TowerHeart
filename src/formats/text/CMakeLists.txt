th_add_library(th_text
    FOLDER "Formats"
    HEADERS
        include/th/text/localisation.hpp
    SOURCES
        src/localisation.cpp
    PUBLIC_DEPS th::container
)
