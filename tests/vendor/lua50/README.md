# Lua 5.0.3

The sources of Lua 5.0.3 as released on lua.org, unmodified: the core and
`lauxlib`, without the standard libraries, the interpreter and `luac`.
License: MIT, see `COPYRIGHT`.

The tests compile Lua source with it and compare the byte code with what the
game stores, so the decompiler is checked against the compiler that made the
scripts. Nothing outside the tests links it, and the files are kept as
upstream ships them: this directory is excluded from formatting.
