#include <th/core/byte_reader.hpp>
#include <th/script/lua50.hpp>

#include <cstring>

namespace th::script {

namespace {

constexpr char kSignature[] = "\x1bLua";

} // namespace

std::vector<Span> findChunks(ByteSpan data)
{
    std::vector<Span> out;
    if (data.size() < 5) {
        return out;
    }
    for (size_t i = 0; i + 5 <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, kSignature, 4) == 0 && data[i + 4] == kLuaVersion50) {
            if (!out.empty()) {
                out.back().end = i;
            }
            out.push_back(Span{i, data.size()});
        }
    }
    return out;
}

Result<LuaChunk> parseChunk(ByteSpan data)
{
    if (data.size() < 5 || std::memcmp(data.data(), kSignature, 4) != 0) {
        return Error("missing Lua signature");
    }
    if (data[4] != kLuaVersion50) {
        return Error("only Lua 5.0 byte code is supported");
    }
    try {
        ByteReader r(data, 5);
        LuaChunk chunk;
        chunk.header.version = kLuaVersion50;
        chunk.header.endianness = r.u8v();
        chunk.header.sizeOfInt = r.u8v();
        chunk.header.sizeOfSizeT = r.u8v();
        chunk.header.sizeOfInstruction = r.u8v();
        r.u8v(); // SIZE_OP
        r.u8v(); // SIZE_A
        r.u8v(); // SIZE_B
        r.u8v(); // SIZE_C
        chunk.header.sizeOfNumber = r.u8v();
        r.skip(chunk.header.sizeOfNumber); // test number
        // the function tree is decoded in Phase 8
        return chunk;
    } catch (const ReadError& e) {
        return Error(std::string("malformed Lua chunk: ") + e.what());
    }
}

std::string disassemble(const LuaChunk& chunk)
{
    (void)chunk;
    return "; Lua 5.0 listing is not implemented yet (see the plan: Phase 8)\n";
}

} // namespace th::script
