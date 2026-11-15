#include <th/script/compile.hpp>

extern "C" {
#include "lauxlib.h"
#include "lobject.h"
#include "lopcodes.h"
#include "lstate.h"
#include "lua.h"
#include "lundump.h"
}

#include <th/core/strings.hpp>

#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

/// Read by lua_game_config.h inside the compiler on every numeral.
extern "C" int th_lua_float_numerals = 1;

namespace th::script {

namespace {

static_assert(sizeof(int) == 4, "the game stores 4 byte ints");
static_assert(sizeof(::Instruction) == 4, "the game stores 4 byte instructions");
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
        block(f->code, static_cast<size_t>(f->sizecode) * sizeof(::Instruction));
    }
};

/// One compile at a time: the numerals are a global of the compiler.
std::mutex& compilerLock()
{
    static std::mutex lock;
    return lock;
}

/// "[string \"\"]:3: '=' expected near 'x'": the line and the message behind
/// the chunk name. A message without that shape is taken whole, without a line.
CompileError errorOf(std::string_view text)
{
    CompileError error;
    error.message = std::string(text);
    const size_t close = text.find("]:");
    if (close == std::string_view::npos) {
        return error;
    }
    size_t at = close + 2;
    int line = 0;
    while (at < text.size() && text[at] >= '0' && text[at] <= '9' && line < 100'000'000) {
        line = line * 10 + (text[at] - '0');
        ++at;
    }
    if (at == close + 2 || text.substr(at, 2) != ": ") {
        return error;
    }
    error.line = line;
    error.message = std::string(text.substr(at + 2));
    return error;
}

/// The first line of `utf8` with a character Windows-1252 lacks, and what it is.
CompileError codePageError(std::string_view utf8)
{
    CompileError error;
    const std::vector<std::string> lines = str::split(utf8, '\n');
    for (size_t i = 0; i < lines.size(); ++i) {
        Result<std::string> raw = str::windows1252FromUtf8(lines[i]);
        if (!raw) {
            error.line = static_cast<int>(i + 1);
            error.message = raw.error().message;
            return error;
        }
    }
    error.message = "the text is not in the code page of the game";
    return error;
}

} // namespace

std::string CompileError::text() const
{
    return line > 0 ? str::format("line {}: {}", line, message) : message;
}

Numerals numeralsOf(const LuaChunk& chunk)
{
    for (const LuaConstant& k : chunk.main.constants) {
        if (k.type == LuaType::Number && k.number != std::floor(k.number) &&
            static_cast<f64>(static_cast<f32>(k.number)) != k.number) {
            return Numerals::Double;
        }
    }
    return Numerals::Game;
}

Compiled compile(std::string_view utf8Source, Numerals numerals)
{
    Compiled out;
    Result<std::string> source = str::windows1252FromUtf8(utf8Source);
    if (!source) {
        out.error = codePageError(utf8Source);
        return out;
    }
    const std::lock_guard<std::mutex> hold(compilerLock());
    lua_State* L = lua_open();
    if (L == nullptr) {
        out.error = CompileError{0, "cannot open a Lua state"};
        return out;
    }
    th_lua_float_numerals = numerals == Numerals::Game ? 1 : 0;
    // the game compiled its scripts under the empty chunk name
    if (luaL_loadbuffer(L, source->data(), source->size(), "") != 0) {
        const char* text = lua_tostring(L, -1);
        out.error = errorOf(text != nullptr ? text : "the chunk does not compile");
        lua_close(L);
        return out;
    }
    // the loader leaves the compiled closure on top of the stack
    const TObject* top = L->top - 1;
    if (!ttisfunction(top) || clvalue(top)->c.isC) {
        lua_close(L);
        out.error = CompileError{0, "the loader left no Lua function on the stack"};
        return out;
    }
    GameDump dump;
    dump.chunk(clvalue(top)->l.p);
    lua_close(L);
    out.bytecode = std::move(dump.out);
    return out;
}

} // namespace th::script
