#include "lua_oracle.hpp"

extern "C" {
#include "lauxlib.h"
#include "lobject.h"
#include "lopcodes.h"
#include "lstate.h"
#include "lua.h"
#include "lundump.h"
}

#include <th/core/strings.hpp>

#include <cstring>
#include <string>

/// Read by lua_game_config.h inside the compiler on every numeral.
extern "C" int th_lua_float_numerals = 1;

namespace th::oracle {

namespace {

static_assert(sizeof(int) == 4, "the game stores 4 byte ints");
static_assert(sizeof(Instruction) == 4, "the game stores 4 byte instructions");
static_assert(sizeof(lua_Number) == 8, "the game stores 8 byte numbers");

/// The dump of ldump.c with the sizes of the game: size_t is written as four
/// bytes whatever the host has.
class GameDump
{
public:
    Bytes out;

    void chunk(const Proto* main)
    {
        block(LUA_SIGNATURE, 4);
        byte(VERSION);
        byte(luaU_endianness());
        byte(4); // int
        byte(4); // size_t
        byte(4); // Instruction
        byte(SIZE_OP);
        byte(SIZE_A);
        byte(SIZE_B);
        byte(SIZE_C);
        byte(8); // lua_Number
        number(TEST_NUMBER);
        function(main, nullptr);
    }

private:
    void block(const void* data, size_t size)
    {
        const u8* p = static_cast<const u8*>(data);
        out.insert(out.end(), p, p + size);
    }

    void byte(int value)
    {
        const u8 x = static_cast<u8>(value);
        block(&x, 1);
    }

    void int32(int value) { block(&value, 4); }

    void size32(size_t value)
    {
        const u32 x = static_cast<u32>(value);
        block(&x, 4);
    }

    void number(lua_Number value) { block(&value, 8); }

    /// Size counts the trailing NUL; no string at all is written as size 0.
    void string(const TString* s)
    {
        if (s == nullptr) {
            size32(0);
            return;
        }
        const size_t size = s->tsv.len + 1;
        size32(size);
        block(getstr(s), size);
    }

    void function(const Proto* f, const TString* parent)
    {
        string(f->source == parent ? nullptr : f->source);
        int32(f->lineDefined);
        byte(f->nups);
        byte(f->numparams);
        byte(f->is_vararg);
        byte(f->maxstacksize);
        int32(f->sizelineinfo);
        block(f->lineinfo, static_cast<size_t>(f->sizelineinfo) * sizeof(int));
        int32(f->sizelocvars);
        for (int i = 0; i < f->sizelocvars; ++i) {
            string(f->locvars[i].varname);
            int32(f->locvars[i].startpc);
            int32(f->locvars[i].endpc);
        }
        int32(f->sizeupvalues);
        for (int i = 0; i < f->sizeupvalues; ++i) {
            string(f->upvalues[i]);
        }
        int32(f->sizek);
        for (int i = 0; i < f->sizek; ++i) {
            const TObject* o = &f->k[i];
            byte(ttype(o));
            switch (ttype(o)) {
            case LUA_TNUMBER: number(nvalue(o)); break;
            case LUA_TSTRING: string(tsvalue(o)); break;
            default: break; // nil carries no value
            }
        }
        int32(f->sizep);
        for (int i = 0; i < f->sizep; ++i) {
            function(f->p[i], f->source);
        }
        int32(f->sizecode);
        block(f->code, static_cast<size_t>(f->sizecode) * sizeof(Instruction));
    }
};

} // namespace

std::string windows1252Of(std::string_view utf8)
{
    Result<std::string> bytes = str::windows1252FromUtf8(utf8);
    return bytes ? std::move(*bytes) : std::string(utf8);
}

Result<Bytes> compileLua50(std::string_view utf8Source, std::string_view chunkName, Numerals numerals)
{
    const std::string source = windows1252Of(utf8Source);
    lua_State* L = lua_open();
    if (L == nullptr) {
        return Error("cannot open a Lua state");
    }
    th_lua_float_numerals = numerals == Numerals::Game ? 1 : 0;
    const std::string name(chunkName);
    const int status = luaL_loadbuffer(L, source.data(), source.size(), name.c_str());
    if (status != 0) {
        const char* text = lua_tostring(L, -1);
        Error error(text != nullptr ? text : "the chunk does not compile", status);
        lua_close(L);
        return error;
    }
    // The loader leaves the compiled closure on top of the stack.
    const TObject* top = L->top - 1;
    if (!ttisfunction(top) || clvalue(top)->c.isC) {
        lua_close(L);
        return Error("the loader left no Lua function on the stack");
    }
    GameDump dump;
    dump.chunk(clvalue(top)->l.p);
    lua_close(L);
    return dump.out;
}

} // namespace th::oracle
