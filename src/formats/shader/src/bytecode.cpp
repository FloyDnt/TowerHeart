#include <th/core/byte_reader.hpp>
#include <th/core/strings.hpp>
#include <th/shader/shader.hpp>

#include <cstring>

// DirectX 9 token stream: a version token, then instruction tokens each
// followed by their parameter tokens, comment blocks and one end token. The
// constant table is a comment block tagged "CTAB".
namespace th::shader {

namespace {

constexpr u32 kEndToken = 0x0000FFFF;
constexpr u16 kCommentOpcode = 0xFFFE;
constexpr u16 kOpcodeMask = 0xFFFF;
constexpr u16 kOpDcl = 31;
constexpr u16 kOpDef = 81;
constexpr u16 kOpDefB = 47;
constexpr u16 kOpDefI = 48;
constexpr u16 kOpTexLd = 66;
constexpr u16 kOpTexLdd = 93;
constexpr u16 kOpTexLdl = 95;

/// Register type of a parameter token: three bits at 28 and two more at 11.
u32 registerTypeOf(u32 token)
{
    return ((token >> 28) & 7u) | (((token >> 11) & 3u) << 3);
}

constexpr u32 kRegisterInput = 1;
constexpr u32 kRegisterSampler = 10;

u32 readU32(ByteSpan bytes, u64 at)
{
    if (at + 4 > bytes.size()) {
        throw ReadError("token stream ends inside a token");
    }
    u32 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

u16 readU16(ByteSpan bytes, u64 at)
{
    if (at + 2 > bytes.size()) {
        throw ReadError("constant table ends inside a field");
    }
    u16 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

f32 readF32(ByteSpan bytes, u64 at)
{
    f32 value = 0;
    const u32 bits = readU32(bytes, at);
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::string readString(ByteSpan table, u64 at)
{
    if (at >= table.size()) {
        throw ReadError("constant table string offset out of range");
    }
    const u8* begin = table.data() + at;
    const u8* end = table.data() + table.size();
    const u8* stop = begin;
    while (stop < end && *stop != 0) {
        ++stop;
    }
    return str::utf8FromFileBytes(
        std::string_view(reinterpret_cast<const char*>(begin), static_cast<size_t>(stop - begin)));
}

/// D3DXSHADER_TYPEINFO: class, type, rows, columns, elements, member count and
/// the offset of the member array, each member a name and a type offset.
ConstantType readType(ByteSpan table, u64 at, int depth)
{
    if (depth > 8) {
        throw ReadError("constant table type nesting too deep");
    }
    ConstantType type;
    type.parameterClass = static_cast<ParameterClass>(readU16(table, at));
    type.type = static_cast<ParameterType>(readU16(table, at + 2));
    type.rows = readU16(table, at + 4);
    type.columns = readU16(table, at + 6);
    type.elements = readU16(table, at + 8);
    const u16 memberCount = readU16(table, at + 10);
    const u32 memberInfo = readU32(table, at + 12);
    for (u16 i = 0; i < memberCount; ++i) {
        const u64 memberAt = static_cast<u64>(memberInfo) + static_cast<u64>(i) * 8;
        StructMember member;
        member.name = readString(table, readU32(table, memberAt));
        member.type = readType(table, readU32(table, memberAt + 4), depth + 1);
        type.members.push_back(std::move(member));
    }
    return type;
}

const char* baseTypeText(ParameterType type)
{
    switch (type) {
    case ParameterType::Void: return "void";
    case ParameterType::Bool: return "bool";
    case ParameterType::Int: return "int";
    case ParameterType::Float: return "float";
    case ParameterType::String: return "string";
    case ParameterType::Texture: return "texture";
    case ParameterType::Texture1D: return "texture1D";
    case ParameterType::Texture2D: return "texture2D";
    case ParameterType::Texture3D: return "texture3D";
    case ParameterType::TextureCube: return "textureCUBE";
    case ParameterType::Sampler: return "sampler";
    case ParameterType::Sampler1D: return "sampler1D";
    case ParameterType::Sampler2D: return "sampler2D";
    case ParameterType::Sampler3D: return "sampler3D";
    case ParameterType::SamplerCube: return "samplerCUBE";
    }
    return "?";
}

} // namespace

const char* stageName(Stage stage)
{
    return stage == Stage::Vertex ? "vertex" : "pixel";
}

const char* registerSetName(RegisterSet set)
{
    switch (set) {
    case RegisterSet::Bool: return "bool";
    case RegisterSet::Int4: return "int4";
    case RegisterSet::Float4: return "float4";
    case RegisterSet::Sampler: return "sampler";
    }
    return "?";
}

const char* parameterClassName(ParameterClass value)
{
    switch (value) {
    case ParameterClass::Scalar: return "scalar";
    case ParameterClass::Vector: return "vector";
    case ParameterClass::MatrixRows: return "matrixRows";
    case ParameterClass::MatrixColumns: return "matrixColumns";
    case ParameterClass::Object: return "object";
    case ParameterClass::Struct: return "struct";
    }
    return "?";
}

const char* parameterTypeName(ParameterType value)
{
    return baseTypeText(value);
}

const char* inputUsageName(InputUsage usage)
{
    switch (usage) {
    case InputUsage::Position: return "position";
    case InputUsage::BlendWeight: return "blendweight";
    case InputUsage::BlendIndices: return "blendindices";
    case InputUsage::Normal: return "normal";
    case InputUsage::PointSize: return "psize";
    case InputUsage::TexCoord: return "texcoord";
    case InputUsage::Tangent: return "tangent";
    case InputUsage::Binormal: return "binormal";
    case InputUsage::TessFactor: return "tessfactor";
    case InputUsage::PositionT: return "positiont";
    case InputUsage::Color: return "color";
    case InputUsage::Fog: return "fog";
    case InputUsage::Depth: return "depth";
    case InputUsage::Sample: return "sample";
    }
    return "?";
}

const char* samplerKindName(SamplerKind kind)
{
    switch (kind) {
    case SamplerKind::Unknown: return "unknown";
    case SamplerKind::Plane: return "2D";
    case SamplerKind::Cube: return "cube";
    case SamplerKind::Volume: return "volume";
    }
    return "?";
}

std::string ConstantType::text() const
{
    std::string out;
    switch (parameterClass) {
    case ParameterClass::Scalar: out = baseTypeText(type); break;
    case ParameterClass::Vector: out = std::string(baseTypeText(type)) + std::to_string(columns); break;
    case ParameterClass::MatrixRows:
    case ParameterClass::MatrixColumns:
        out = std::string(baseTypeText(type)) + std::to_string(rows) + "x" + std::to_string(columns);
        break;
    case ParameterClass::Object: out = baseTypeText(type); break;
    case ParameterClass::Struct:
        out = "struct{";
        for (size_t i = 0; i < members.size(); ++i) {
            if (i != 0) {
                out += ", ";
            }
            out += members[i].type.text();
            out += ' ';
            out += members[i].name;
        }
        out += '}';
        break;
    }
    if (elements > 1) {
        out += '[';
        out += std::to_string(elements);
        out += ']';
    }
    return out;
}

std::string Constant::registerName() const
{
    const char prefix = registerSet == RegisterSet::Sampler ? 's'
                        : registerSet == RegisterSet::Bool  ? 'b'
                        : registerSet == RegisterSet::Int4  ? 'i'
                                                            : 'c';
    return std::string(1, prefix) + std::to_string(registerIndex);
}

const Constant* ConstantTable::find(std::string_view name) const
{
    for (const Constant& constant : constants) {
        if (constant.name == name) {
            return &constant;
        }
    }
    return nullptr;
}

std::string ByteCode::profile() const
{
    return std::string(stage == Stage::Vertex ? "vs_" : "ps_") + std::to_string(major) + "_" + std::to_string(minor);
}

bool ByteCode::declaresInput(InputUsage usage) const
{
    for (const InputDeclaration& input : inputs) {
        if (input.usage == usage) {
            return true;
        }
    }
    return false;
}

Result<ConstantTable> parseConstantTable(ByteSpan table)
{
    try {
        // D3DXSHADER_CONSTANTTABLE: size, creator, version, constant count,
        // constant info offset, flags, target; offsets count from the first
        // byte after the tag
        const u32 size = readU32(table, 0);
        if (size < 28) {
            return Error("constant table header of " + std::to_string(size) + " bytes is too small");
        }
        ConstantTable out;
        out.creator = readString(table, readU32(table, 4));
        out.version = readU32(table, 8);
        const u32 count = readU32(table, 12);
        const u32 infoAt = readU32(table, 16);
        out.flags = readU32(table, 20);
        out.target = readString(table, readU32(table, 24));
        if (count > 4096) {
            return Error("constant table claims " + std::to_string(count) + " constants");
        }
        for (u32 i = 0; i < count; ++i) {
            // D3DXSHADER_CONSTANTINFO: name, register set, index, count, a
            // reserved word, type offset, default value offset
            const u64 at = static_cast<u64>(infoAt) + static_cast<u64>(i) * 20;
            Constant constant;
            constant.name = readString(table, readU32(table, at));
            constant.registerSet = static_cast<RegisterSet>(readU16(table, at + 4));
            constant.registerIndex = readU16(table, at + 6);
            constant.registerCount = readU16(table, at + 8);
            constant.type = readType(table, readU32(table, at + 12), 0);
            if (const u32 defaultAt = readU32(table, at + 16); defaultAt != 0) {
                const u32 floats = static_cast<u32>(constant.registerCount) * 4;
                for (u32 f = 0; f < floats; ++f) {
                    constant.defaultValue.push_back(readF32(table, static_cast<u64>(defaultAt) + f * 4));
                }
            }
            out.constants.push_back(std::move(constant));
        }
        return out;
    } catch (const ReadError& error) {
        return Error(error.what());
    }
}

Result<ByteCode> parseByteCode(ByteSpan tokens)
{
    if (tokens.size() < 8 || tokens.size() % 4 != 0) {
        return Error("a token stream holds whole tokens and at least a version and an end");
    }
    try {
        const u32 version = readU32(tokens, 0);
        const u16 kind = static_cast<u16>(version >> 16);
        if (kind != 0xFFFE && kind != 0xFFFF) {
            return Error("not a shader token stream: no version token in front");
        }
        ByteCode code;
        code.stage = kind == 0xFFFE ? Stage::Vertex : Stage::Pixel;
        code.major = static_cast<u8>((version >> 8) & 0xFF);
        code.minor = static_cast<u8>(version & 0xFF);

        u64 at = 4;
        bool ended = false;
        while (at + 4 <= tokens.size()) {
            const u32 token = readU32(tokens, at);
            at += 4;
            if (token == kEndToken) {
                ended = true;
                break;
            }
            const u16 opcode = static_cast<u16>(token & kOpcodeMask);
            if (opcode == kCommentOpcode) {
                const u64 length = static_cast<u64>((token >> 16) & 0x7FFF) * 4;
                if (at + length > tokens.size()) {
                    return Error("comment block runs past the end of the token stream");
                }
                const ByteSpan body = tokens.subspan(static_cast<size_t>(at), static_cast<size_t>(length));
                if (body.size() >= 4 && std::memcmp(body.data(), "CTAB", 4) == 0) {
                    Result<ConstantTable> table = parseConstantTable(body.subspan(4));
                    if (!table) {
                        return table.error();
                    }
                    code.constantTable = std::move(*table);
                }
                at += length;
                continue;
            }
            // the parameter count sits in the token from shader model 2 on; a
            // 1.x stream marks every parameter token with its high bit instead
            u64 parameters = (token >> 24) & 0xF;
            if (code.major < 2) {
                parameters = 0;
                while (at + parameters * 4 + 4 <= tokens.size() &&
                       (readU32(tokens, at + parameters * 4) & 0x80000000u) != 0) {
                    ++parameters;
                }
            }
            if (at + parameters * 4 > tokens.size()) {
                return Error("instruction runs past the end of the token stream");
            }
            if (opcode == kOpDcl && parameters >= 2) {
                const u32 declaration = readU32(tokens, at);
                const u32 target = readU32(tokens, at + 4);
                const u32 registerType = registerTypeOf(target);
                const u16 registerIndex = static_cast<u16>(target & 0x7FF);
                if (registerType == kRegisterSampler) {
                    code.samplers.push_back({registerIndex, static_cast<SamplerKind>((declaration >> 27) & 0xF)});
                } else if (registerType == kRegisterInput && code.stage == Stage::Vertex) {
                    InputDeclaration input;
                    input.usage = static_cast<InputUsage>(declaration & 0x1F);
                    input.usageIndex = static_cast<u8>((declaration >> 16) & 0xF);
                    input.registerIndex = registerIndex;
                    code.inputs.push_back(input);
                }
            } else if (opcode != kOpDef && opcode != kOpDefB && opcode != kOpDefI) {
                ++code.instructions;
                if (opcode == kOpTexLd || opcode == kOpTexLdd || opcode == kOpTexLdl) {
                    ++code.textureLoads;
                }
            }
            at += parameters * 4;
        }
        if (!ended) {
            return Error("token stream has no end token");
        }
        return code;
    } catch (const ReadError& error) {
        return Error(error.what());
    }
}

} // namespace th::shader
