#include "lua_oracle.hpp"

extern "C" {
#include "lauxlib.h"
#include "lobject.h"
#include "lopcodes.h"
#include "lstate.h"
#include "lua.h"
#include "lundump.h"
}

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
    // 0x80..0x9F of the code page; zero where the code page has no character
    static constexpr u32 kHigh[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                      0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
                                      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                      0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
    std::string out;
    out.reserve(utf8.size());
    for (size_t at = 0; at < utf8.size();) {
        const auto lead = static_cast<u8>(utf8[at]);
        size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (length > utf8.size() - at) {
            length = 1;
        }
        u32 code = length == 1 ? lead : lead & (0xFFU >> (length + 1));
        for (size_t i = 1; i < length; ++i) {
            code = (code << 6) | (static_cast<u8>(utf8[at + i]) & 0x3FU);
        }
        char byte = 0;
        bool mapped = false;
        if (length == 1) {
            byte = utf8[at];
            mapped = true;
        } else if (code >= 0xA0 && code <= 0xFF) {
            byte = static_cast<char>(code);
            mapped = true;
        } else {
            for (u32 i = 0; i < 32 && !mapped; ++i) {
                if (kHigh[i] != 0 && kHigh[i] == code) {
                    byte = static_cast<char>(0x80 + i);
                    mapped = true;
                }
            }
        }
        if (mapped) {
            out.push_back(byte);
        } else {
            out.append(utf8.substr(at, length));
        }
        at += length;
    }
    return out;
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
