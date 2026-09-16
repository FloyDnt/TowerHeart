th_add_library(th_effect
    FOLDER "Formats"
    HEADERS
        include/th/effect/effect.hpp
    SOURCES
        src/effect.cpp
    PUBLIC_DEPS th::container
)
