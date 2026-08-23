th_add_library(th_project
    FOLDER "Project"
    HEADERS
        include/th/project/project.hpp
        include/th/project/catalog.hpp
    SOURCES
        src/project.cpp
        src/catalog.cpp
    PUBLIC_DEPS th::container
)
