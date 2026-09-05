th_add_library(th_text
    FOLDER "Formats"
    HEADERS
        include/th/text/localisation.hpp
        include/th/text/quests.hpp
        include/th/text/spreadsheet.hpp
    SOURCES
        src/localisation.cpp
        src/quests.cpp
        src/spreadsheet.cpp
    PUBLIC_DEPS th::container
)
