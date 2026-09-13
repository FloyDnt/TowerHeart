th_add_library(th_lab
    FOLDER "Project"
    HEADERS
        include/th/lab/address.hpp
        include/th/lab/hex.hpp
        include/th/lab/stats.hpp
        include/th/lab/diff.hpp
        include/th/lab/find.hpp
        include/th/lab/report.hpp
    SOURCES
        src/address.cpp
        src/hex.cpp
        src/stats.cpp
        src/diff.cpp
        src/find.cpp
        src/report.cpp
    PUBLIC_DEPS th::container th::project
)
