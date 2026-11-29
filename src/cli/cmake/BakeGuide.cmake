# Bakes the pages of the guide into a header, so that thcli prints and serves
# them with no file of its own read at run time.
#
# Invoked at build time as a custom command:
#   cmake -DOUT=<header> -DFILES="<a.md>;<b.md>;..." -P BakeGuide.cmake
#
# Each page becomes a byte array; its id is the file name without .md. A
# carriage return is left out, so a page reads the same whatever line ends the
# checkout gave it. The pages are listed in the order of their ids.

if(NOT DEFINED OUT OR NOT DEFINED FILES)
    message(FATAL_ERROR "BakeGuide.cmake needs -DOUT=<header> -DFILES=<a.md;b.md;...>")
endif()

# sorted by id: by the full path functions-a.md would come before functions.md
set(ids "")
foreach(source ${FILES})
    get_filename_component(id "${source}" NAME_WLE)
    list(APPEND ids "${id}")
    set(source_of_${id} "${source}")
endforeach()
list(SORT ids)

set(body "#pragma once\n\n#include <cstddef>\n#include <string_view>\n\nnamespace th::cli::baked {\n\n")
set(rows "")
set(index 0)
foreach(id ${ids})
    set(source "${source_of_${id}}")
    file(READ "${source}" hex HEX)
    # 32 bytes a line of the header
    string(REGEX REPLACE "(................................................................)" "\\1\n" hex "${hex}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
    string(REPLACE "0x0d," "" bytes "${bytes}")
    # a terminating zero keeps an empty page a valid array; it is not counted
    string(APPEND body "inline constexpr unsigned char kPage${index}[] = {${bytes}0x00};\n")
    string(APPEND rows "    {\"${id}\", kPage${index}, sizeof(kPage${index}) - 1},\n")
    math(EXPR index "${index} + 1")
endforeach()

string(APPEND body "\nstruct BakedPage\n{\n    std::string_view id;\n    const unsigned char* bytes;\n    std::size_t size;\n};\n\n")
string(APPEND body "inline constexpr BakedPage kPages[] = {\n${rows}};\n\n} // namespace th::cli::baked\n")

file(WRITE "${OUT}" "${body}")
