# Lua 5.0.3 as released on lua.org, unmodified (MIT, see COPYRIGHT): the
# compiler the script tests hold the decompiler against. Only the core and
# lauxlib are built; the standard libraries, the interpreter and luac are not
# part of this copy. Nothing outside the tests links it.
add_library(lua50 STATIC
    src/lapi.c
    src/lcode.c
    src/ldebug.c
    src/ldo.c
    src/ldump.c
    src/lfunc.c
    src/lgc.c
    src/llex.c
    src/lmem.c
    src/lobject.c
    src/lopcodes.c
    src/lparser.c
    src/lstate.c
    src/lstring.c
    src/ltable.c
    src/ltm.c
    src/lundump.c
    src/lvm.c
    src/lzio.c
    src/lib/lauxlib.c
)
# The oracle reads the compiled prototype straight out of the state, so the
# internal headers are exported along with the public ones.
target_include_directories(lua50 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_definitions(lua50 PRIVATE _CRT_SECURE_NO_WARNINGS)
    # Code of 2003 built for x64: the narrowing of size_t and pointer
    # differences to int and the pointer hash truncation are its own business.
    target_compile_options(lua50 PRIVATE /W3 /wd4244 /wd4267 /wd4311 /wd4334)
    # /O2 of MSVC 19.51 miscompiles computesizes() in ltable.c: the array
    # size (n == -1) ? 0 : (1 << n) comes out as 1 << 31 for n == -1 although
    # that branch is never taken, and the first table rehash of every
    # compile reads far outside the array part. /O1 keeps the code honest;
    # it is swapped in through the directory flags so nothing overrides /O2
    # on the command line and warns about it.
    foreach(config RELEASE RELWITHDEBINFO)
        string(REPLACE "/O2" "/O1" CMAKE_C_FLAGS_${config} "${CMAKE_C_FLAGS_${config}}")
    endforeach()
endif()
set_target_properties(lua50 PROPERTIES FOLDER "Tests/Vendor")
