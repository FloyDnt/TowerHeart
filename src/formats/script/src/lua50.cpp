#include <th/core/byte_reader.hpp>
#include <th/core/strings.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace th::script {

namespace {

constexpr char kSignature[] = "\x1bLua";
constexpr u64 kHeaderSize = 22; // signature, version, nine sizes, test number
constexpr f64 kTestNumberTolerance = 1e-3;

/// A function nested deeper than this is not something the compiler of the
/// game produces; the limit keeps a broken chunk from running the stack out.
constexpr u64 kMaxDepth = 200;

/// Smallest byte size an entry of a counted block can take, so a count read
/// out of broken data is rejected before anything is reserved.
constexpr u64 kMinString = 4;   // the size prefix alone
constexpr u64 kMinLocal = 12;   // string prefix, startpc, endpc
constexpr u64 kMinConstant = 1; // the type byte alone
constexpr u64 kMinFunction = 24;

class ChunkReader
{
public:
    explicit ChunkReader(ByteSpan data) : m_reader(data) {}

    [[nodiscard]] u64 tell() const { return m_reader.tell(); }

    LuaHeader readHeader()
    {
        LuaHeader header;
        m_reader.skip(4); // the signature, already matched
        header.version = m_reader.u8v();
        header.endianness = m_reader.u8v();
        header.sizeOfInt = m_reader.u8v();
        header.sizeOfSizeT = m_reader.u8v();
        header.sizeOfInstruction = m_reader.u8v();
        header.sizeOp = m_reader.u8v();
        header.sizeA = m_reader.u8v();
        header.sizeB = m_reader.u8v();
        header.sizeC = m_reader.u8v();
        header.sizeOfNumber = m_reader.u8v();
        if (header.version != kLuaVersion50) {
            fail("byte code version 0x" + hex(header.version) + ", expected 0x50");
        }
        if (header.endianness != 1) {
            fail("big endian byte code is not supported");
        }
        if (header.sizeOfInt != 4 || header.sizeOfSizeT != 4 || header.sizeOfInstruction != 4) {
            fail("int/size_t/instruction sizes " + std::to_string(header.sizeOfInt) + "/" +
                 std::to_string(header.sizeOfSizeT) + "/" + std::to_string(header.sizeOfInstruction) +
                 ", expected 4/4/4");
        }
        if (header.sizeOp != 6 || header.sizeA != 8 || header.sizeB != 9 || header.sizeC != 9) {
            fail("instruction fields " + std::to_string(header.sizeOp) + "/" + std::to_string(header.sizeA) + "/" +
                 std::to_string(header.sizeB) + "/" + std::to_string(header.sizeC) + " bits, expected 6/8/9/9");
        }
        if (header.sizeOfNumber != 8) {
            fail("number size " + std::to_string(header.sizeOfNumber) + ", expected 8");
        }
        header.testNumber = m_reader.f64v();
        if (std::abs(header.testNumber - kLuaTestNumber) > kTestNumberTolerance) {
            fail("test number does not match the number format");
        }
        return header;
    }

    void readFunction(LuaFunction& function, const std::string& parentSource, u64 depth)
    {
        if (depth > kMaxDepth) {
            fail("functions nested deeper than " + std::to_string(kMaxDepth) + " levels");
        }
        function.source = readString();
        if (function.source.empty()) {
            function.source = parentSource; // stored empty when it repeats the parent
        }
        function.lineDefined = m_reader.i32v();
        function.numUpvalues = m_reader.u8v();
        function.numParams = m_reader.u8v();
        const u8 vararg = m_reader.u8v();
        if (vararg > 1) {
            fail("is_vararg is " + std::to_string(vararg));
        }
        function.isVararg = vararg != 0;
        function.maxStack = m_reader.u8v();

        const u64 lines = count(4, "line info");
        function.lineInfo = m_reader.readArray<i32>(lines);

        const u64 locals = count(kMinLocal, "locals");
        function.locals.reserve(static_cast<size_t>(locals));
        for (u64 i = 0; i < locals; ++i) {
            LuaLocal local;
            local.name = readString();
            local.startPc = m_reader.i32v();
            local.endPc = m_reader.i32v();
            function.locals.push_back(std::move(local));
        }

        const u64 upvalues = count(kMinString, "upvalues");
        function.upvalues.reserve(static_cast<size_t>(upvalues));
        for (u64 i = 0; i < upvalues; ++i) {
            function.upvalues.push_back(readString());
        }

        const u64 constants = count(kMinConstant, "constants");
        function.constants.reserve(static_cast<size_t>(constants));
        for (u64 i = 0; i < constants; ++i) {
            function.constants.push_back(readConstant());
        }

        // The nested functions sit between the constants and the code.
        const u64 children = count(kMinFunction, "nested functions");
        function.children.resize(static_cast<size_t>(children));
        for (LuaFunction& child : function.children) {
            readFunction(child, function.source, depth + 1);
        }

        const u64 code = count(4, "instructions");
        function.code = m_reader.readArray<u32>(code);
        if (!function.lineInfo.empty() && function.lineInfo.size() != function.code.size()) {
            fail("line info of " + std::to_string(function.lineInfo.size()) + " entries against " +
                 std::to_string(function.code.size()) + " instructions");
        }
    }

private:
    [[noreturn]] void fail(const std::string& what) const
    {
        throw ReadError(what + " at offset " + std::to_string(m_reader.tell()));
    }

    static std::string hex(u8 value)
    {
        constexpr char kDigits[] = "0123456789abcdef";
        return std::string{kDigits[value >> 4], kDigits[value & 0xF]};
    }

    /// An i32 count whose entries cannot fit in what is left is broken data,
    /// not a huge allocation.
    u64 count(u64 minEntrySize, const char* what)
    {
        const i32 n = m_reader.i32v();
        if (n < 0) {
            fail(std::string("negative count of ") + what);
        }
        const u64 value = static_cast<u64>(n);
        if (value > m_reader.remaining() / minEntrySize) {
            fail(std::to_string(value) + " " + what + " do not fit in the remaining " +
                 std::to_string(m_reader.remaining()) + " bytes");
        }
        return value;
    }

    /// size_t byte count including one trailing NUL; 0 means no string at
    /// all. Only that one NUL is dropped: a string may end in NUL bytes of
    /// its own (one hand patched chunk of the game does).
    std::string readString()
    {
        const u32 size = m_reader.u32v();
        if (size == 0) {
            return {};
        }
        ByteSpan raw = m_reader.bytes(size);
        size_t n = raw.size();
        if (n > 0 && raw[n - 1] == 0) {
            --n;
        }
        return str::utf8FromFileBytes(std::string_view(reinterpret_cast<const char*>(raw.data()), n));
    }

    LuaConstant readConstant()
    {
        LuaConstant constant;
        const u8 tag = m_reader.u8v();
        switch (tag) {
        case static_cast<u8>(LuaType::Nil): constant.type = LuaType::Nil; break;
        case static_cast<u8>(LuaType::Boolean):
            constant.type = LuaType::Boolean;
            constant.boolean = m_reader.u8v() != 0;
            break;
        case static_cast<u8>(LuaType::Number):
            constant.type = LuaType::Number;
            constant.number = m_reader.f64v();
            break;
        case static_cast<u8>(LuaType::String):
            constant.type = LuaType::String;
            constant.string = readString();
            break;
        default: fail("constant of type " + std::to_string(tag));
        }
        return constant;
    }

    ByteReader m_reader;
};

} // namespace

u64 LuaFunction::functionCount() const
{
    u64 total = 1;
    for (const LuaFunction& child : children) {
        total += child.functionCount();
    }
    return total;
}

u64 LuaFunction::depth() const
{
    u64 deepest = 0;
    for (const LuaFunction& child : children) {
        deepest = std::max(deepest, child.depth() + 1);
    }
    return deepest;
}

std::string sourceNumberText(f64 value)
{
    char buffer[64];
    if (std::floor(value) == value && std::fabs(value) < 1e15) {
        std::snprintf(buffer, sizeof(buffer), "%.0f", value);
        return buffer;
    }
    const bool isFloat = static_cast<f64>(static_cast<f32>(value)) == value;
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(buffer, sizeof(buffer), "%.*g", digits, value);
        const f64 back = std::strtod(buffer, nullptr);
        if (isFloat ? static_cast<f64>(static_cast<f32>(back)) == value : back == value) {
            return buffer;
        }
    }
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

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
    if (data.size() < kHeaderSize || std::memcmp(data.data(), kSignature, 4) != 0) {
        return Error("missing Lua signature");
    }
    try {
        ChunkReader reader(data);
        LuaChunk chunk;
        chunk.header = reader.readHeader();
        reader.readFunction(chunk.main, {}, 0);
        chunk.size = reader.tell();
        return chunk;
    } catch (const ReadError& e) {
        return Error(std::string("malformed Lua chunk: ") + e.what());
    }
}

} // namespace th::script
