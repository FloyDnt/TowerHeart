#include <th/core/byte_reader.hpp>
#include <th/shader/shader.hpp>

#include <cstdio>
#include <cstring>

// The token stream read back as text, in the assembly spelling of DirectX 9:
// a version token, then one token per instruction carrying its opcode, the
// modifiers of its result and the number of parameter tokens that follow. A
// parameter token names a register file, an index and either the components it
// writes or the components it reads.
namespace th::shader {

namespace {

constexpr u32 kEndToken = 0x0000FFFF;
constexpr u16 kCommentOpcode = 0xFFFE;

namespace op {
inline constexpr u16 kNop = 0;
inline constexpr u16 kCall = 25;
inline constexpr u16 kCallNz = 26;
inline constexpr u16 kRet = 28;
inline constexpr u16 kEndLoop = 29;
inline constexpr u16 kLabel = 30;
inline constexpr u16 kDcl = 31;
inline constexpr u16 kRep = 38;
inline constexpr u16 kEndRep = 39;
inline constexpr u16 kIf = 40;
inline constexpr u16 kIfc = 41;
inline constexpr u16 kElse = 42;
inline constexpr u16 kEndIf = 43;
inline constexpr u16 kBreak = 44;
inline constexpr u16 kBreakc = 45;
inline constexpr u16 kDefB = 47;
inline constexpr u16 kDefI = 48;
inline constexpr u16 kDef = 81;
inline constexpr u16 kSetp = 94;
inline constexpr u16 kBreakp = 96;
inline constexpr u16 kTexLd = 66;
} // namespace op

/// texld carries how it reads the coordinate in the same field an if carries
/// its comparison: 1 divides by w, 2 biases the mip level.
const char* textureLoadSuffix(u32 token)
{
    switch ((token >> 16) & 0xFFu) {
    case 1: return "p";
    case 2: return "b";
    default: return "";
    }
}

/// The first parameter of these writes nothing: they either take sources
/// alone or take no parameter at all.
bool writesResult(u16 opcode)
{
    switch (opcode) {
    case op::kNop:
    case op::kCall:
    case op::kCallNz:
    case op::kRet:
    case op::kEndLoop:
    case op::kLabel:
    case op::kRep:
    case op::kEndRep:
    case op::kIf:
    case op::kIfc:
    case op::kElse:
    case op::kEndIf:
    case op::kBreak:
    case op::kBreakc:
    case op::kBreakp: return false;
    default: return true;
    }
}

u32 readU32(ByteSpan bytes, u64 at)
{
    if (at + 4 > bytes.size()) {
        throw ReadError("token stream ends inside a token");
    }
    u32 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

f32 asFloat(u32 bits)
{
    f32 value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

/// Three bits of the register type sit at 28 and two more at 11.
RegisterType registerTypeOf(u32 token)
{
    return static_cast<RegisterType>(((token >> 28) & 7u) | (((token >> 11) & 3u) << 3));
}

const char* componentName(u8 component)
{
    switch (component & 3u) {
    case 0: return "x";
    case 1: return "y";
    case 2: return "z";
    default: return "w";
    }
}

const char* samplerSuffix(SamplerKind kind)
{
    switch (kind) {
    case SamplerKind::Plane: return "2d";
    case SamplerKind::Cube: return "cube";
    case SamplerKind::Volume: return "volume";
    default: return "unknown";
    }
}

/// Nine significant digits with an exponent of at least three, which is how
/// the assembly listings of DirectX spell a constant.
std::string floatText(f32 value)
{
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
    std::string out(buffer);
    const size_t e = out.find('e');
    if (e == std::string::npos || e + 2 >= out.size()) {
        return out;
    }
    const size_t head = e + 2; // the sign of the exponent belongs to the head
    size_t digit = head;
    while (digit + 1 < out.size() && out[digit] == '0') {
        ++digit;
    }
    std::string exponent = out.substr(digit);
    while (exponent.size() < 3) {
        exponent.insert(exponent.begin(), '0');
    }
    return out.substr(0, head) + exponent;
}

const char* comparisonName(Comparison comparison)
{
    switch (comparison) {
    case Comparison::None: return "";
    case Comparison::Greater: return "_gt";
    case Comparison::Equal: return "_eq";
    case Comparison::GreaterEqual: return "_ge";
    case Comparison::Less: return "_lt";
    case Comparison::NotEqual: return "_ne";
    case Comparison::LessEqual: return "_le";
    }
    return "";
}

/// What a source modifier writes after the register. The shaders of the game
/// carry none of these; the spelling is the one of the assembly language.
const char* modifierSuffix(SourceModifier modifier)
{
    switch (modifier) {
    case SourceModifier::Bias:
    case SourceModifier::BiasNegate: return "_bias";
    case SourceModifier::Sign:
    case SourceModifier::SignNegate: return "_bx2";
    case SourceModifier::X2:
    case SourceModifier::X2Negate: return "_x2";
    case SourceModifier::DivideByZ: return "_dz";
    case SourceModifier::DivideByW: return "_dw";
    case SourceModifier::Abs:
    case SourceModifier::AbsNegate: return "_abs";
    default: return "";
    }
}

/// What it writes in front of it.
const char* modifierPrefix(SourceModifier modifier)
{
    switch (modifier) {
    case SourceModifier::Negate:
    case SourceModifier::BiasNegate:
    case SourceModifier::SignNegate:
    case SourceModifier::X2Negate:
    case SourceModifier::AbsNegate: return "-";
    case SourceModifier::Complement: return "1-";
    case SourceModifier::Not: return "!";
    default: return "";
    }
}

/// Reads one parameter token into an operand; `at` walks past it and past the
/// address token when the operand is indexed by a register. The result
/// modifiers of a destination land in `modifiers`.
Operand readOperand(ByteSpan tokens, u64& at, bool destination, u8 major, Stage stage, u8* modifiers = nullptr)
{
    const u32 token = readU32(tokens, at);
    at += 4;
    Operand out;
    out.stage = stage;
    out.destination = destination;
    out.type = registerTypeOf(token);
    out.index = static_cast<u16>(token & 0x7FFu);
    out.relative = ((token >> 13) & 1u) != 0;
    if (destination) {
        out.writeMask = static_cast<u8>((token >> 16) & 0xFu);
        if (modifiers != nullptr) {
            *modifiers = static_cast<u8>((token >> 20) & 0xFu);
        }
    } else {
        for (u32 i = 0; i < 4; ++i) {
            out.swizzle[i] = static_cast<u8>((token >> (16 + i * 2)) & 3u);
        }
        out.modifier = static_cast<SourceModifier>((token >> 24) & 0xFu);
    }
    if (out.relative && major >= 2) {
        // from shader model 2 on the address register rides in a token of its
        // own; before that it is always a0.x
        const u32 address = readU32(tokens, at);
        at += 4;
        out.relativeType = registerTypeOf(address);
        out.relativeIndex = static_cast<u16>(address & 0x7FFu);
        out.relativeComponent = static_cast<u8>((address >> 16) & 3u);
    }
    return out;
}

} // namespace

const char* opcodeName(u16 opcode)
{
    switch (opcode) {
    case 0: return "nop";
    case 1: return "mov";
    case 2: return "add";
    case 3: return "sub";
    case 4: return "mad";
    case 5: return "mul";
    case 6: return "rcp";
    case 7: return "rsq";
    case 8: return "dp3";
    case 9: return "dp4";
    case 10: return "min";
    case 11: return "max";
    case 12: return "slt";
    case 13: return "sge";
    case 14: return "exp";
    case 15: return "log";
    case 16: return "lit";
    case 17: return "dst";
    case 18: return "lrp";
    case 19: return "frc";
    case 20: return "m4x4";
    case 21: return "m4x3";
    case 22: return "m3x4";
    case 23: return "m3x3";
    case 24: return "m3x2";
    case 25: return "call";
    case 26: return "callnz";
    case 27: return "loop";
    case 28: return "ret";
    case 29: return "endloop";
    case 30: return "label";
    case 31: return "dcl";
    case 32: return "pow";
    case 33: return "crs";
    case 34: return "sgn";
    case 35: return "abs";
    case 36: return "nrm";
    case 37: return "sincos";
    case 38: return "rep";
    case 39: return "endrep";
    case 40: return "if";
    case 41: return "if";
    case 42: return "else";
    case 43: return "endif";
    case 44: return "break";
    case 45: return "break";
    case 46: return "mova";
    case 47: return "defb";
    case 48: return "defi";
    case 64: return "texcoord";
    case 65: return "texkill";
    case 66: return "texld";
    case 67: return "texbem";
    case 68: return "texbeml";
    case 69: return "texreg2ar";
    case 70: return "texreg2gb";
    case 71: return "texm3x2pad";
    case 72: return "texm3x2tex";
    case 73: return "texm3x3pad";
    case 74: return "texm3x3tex";
    case 75: return "reserved0";
    case 76: return "texm3x3spec";
    case 77: return "texm3x3vspec";
    case 78: return "expp";
    case 79: return "logp";
    case 80: return "cnd";
    case 81: return "def";
    case 82: return "texreg2rgb";
    case 83: return "texdp3tex";
    case 84: return "texm3x2depth";
    case 85: return "texdp3";
    case 86: return "texm3x3";
    case 87: return "texdepth";
    case 88: return "cmp";
    case 89: return "bem";
    case 90: return "dp2add";
    case 91: return "dsx";
    case 92: return "dsy";
    case 93: return "texldd";
    case 94: return "setp";
    case 95: return "texldl";
    case 96: return "breakp";
    default: return "?";
    }
}

const char* registerTypeName(RegisterType type)
{
    switch (type) {
    case RegisterType::Temp: return "temp";
    case RegisterType::Input: return "input";
    case RegisterType::Const: return "const";
    case RegisterType::Address: return "address";
    case RegisterType::RasterOut: return "rasterOut";
    case RegisterType::AttributeOut: return "attributeOut";
    case RegisterType::TextureOut: return "textureOut";
    case RegisterType::ConstInt: return "constInt";
    case RegisterType::ColorOut: return "colorOut";
    case RegisterType::DepthOut: return "depthOut";
    case RegisterType::Sampler: return "sampler";
    case RegisterType::Const2: return "const2";
    case RegisterType::Const3: return "const3";
    case RegisterType::Const4: return "const4";
    case RegisterType::ConstBool: return "constBool";
    case RegisterType::Loop: return "loop";
    case RegisterType::TempFloat16: return "tempFloat16";
    case RegisterType::Misc: return "misc";
    case RegisterType::Label: return "label";
    case RegisterType::Predicate: return "predicate";
    }
    return "?";
}

const char* sourceModifierName(SourceModifier modifier)
{
    switch (modifier) {
    case SourceModifier::None: return "none";
    case SourceModifier::Negate: return "negate";
    case SourceModifier::Bias: return "bias";
    case SourceModifier::BiasNegate: return "biasNegate";
    case SourceModifier::Sign: return "bx2";
    case SourceModifier::SignNegate: return "bx2Negate";
    case SourceModifier::Complement: return "complement";
    case SourceModifier::X2: return "x2";
    case SourceModifier::X2Negate: return "x2Negate";
    case SourceModifier::DivideByZ: return "divideByZ";
    case SourceModifier::DivideByW: return "divideByW";
    case SourceModifier::Abs: return "abs";
    case SourceModifier::AbsNegate: return "absNegate";
    case SourceModifier::Not: return "not";
    }
    return "?";
}

std::string Operand::text() const
{
    std::string out = modifierPrefix(modifier);
    switch (type) {
    case RegisterType::Temp: out += "r" + std::to_string(index); break;
    case RegisterType::Input: out += "v" + std::to_string(index); break;
    case RegisterType::Const: out += "c" + std::to_string(index); break;
    case RegisterType::Const2: out += "c" + std::to_string(index + 2048); break;
    case RegisterType::Const3: out += "c" + std::to_string(index + 4096); break;
    case RegisterType::Const4: out += "c" + std::to_string(index + 6144); break;
    // the same number is the address register of a vertex program and the
    // texture coordinate file of a pixel one
    case RegisterType::Address: out += (stage == Stage::Pixel ? "t" : "a") + std::to_string(index); break;
    case RegisterType::RasterOut: out += index == 0 ? "oPos" : (index == 1 ? "oFog" : "oPts"); break;
    case RegisterType::AttributeOut: out += "oD" + std::to_string(index); break;
    case RegisterType::TextureOut: out += "oT" + std::to_string(index); break;
    case RegisterType::ConstInt: out += "i" + std::to_string(index); break;
    case RegisterType::ColorOut: out += "oC" + std::to_string(index); break;
    case RegisterType::DepthOut: out += "oDepth"; break;
    case RegisterType::Sampler: out += "s" + std::to_string(index); break;
    case RegisterType::ConstBool: out += "b" + std::to_string(index); break;
    case RegisterType::Loop: out += "aL"; break;
    case RegisterType::TempFloat16: out += "h" + std::to_string(index); break;
    case RegisterType::Misc: out += index == 0 ? "vPos" : "vFace"; break;
    case RegisterType::Label: out += "l" + std::to_string(index); break;
    case RegisterType::Predicate: out += "p" + std::to_string(index); break;
    }
    if (relative) {
        out += "[";
        if (relativeType == RegisterType::Loop) {
            out += "aL";
        } else {
            out += "a" + std::to_string(relativeIndex) + "." + componentName(relativeComponent);
        }
        out += "]";
    }
    out += modifierSuffix(modifier);
    if (destination) {
        // a full mask is the whole register and writes nothing
        if (writeMask != 0xF && writeMask != 0) {
            out += ".";
            for (u8 i = 0; i < 4; ++i) {
                if ((writeMask & (1u << i)) != 0) {
                    out += componentName(i);
                }
            }
        }
        return out;
    }
    if (swizzle[0] == 0 && swizzle[1] == 1 && swizzle[2] == 2 && swizzle[3] == 3) {
        return out; // reads the register as it stands
    }
    out += ".";
    if (swizzle[0] == swizzle[1] && swizzle[1] == swizzle[2] && swizzle[2] == swizzle[3]) {
        out += componentName(swizzle[0]); // one component in all four slots
        return out;
    }
    for (const u8 component : swizzle) {
        out += componentName(component);
    }
    return out;
}

std::string Instruction::text() const
{
    std::string out;
    if (predicate) {
        out += "(" + predicate->text() + ") ";
    }
    out += name;
    bool first = true;
    const auto separate = [&out, &first]() {
        out += first ? " " : ", ";
        first = false;
    };
    for (const Operand& operand : operands) {
        separate();
        out += operand.text();
    }
    for (const f32 value : constants) {
        separate();
        out += floatText(value);
    }
    for (const i32 value : integers) {
        separate();
        // defb states a flag, defi four numbers
        out += opcode == op::kDefB ? (value != 0 ? "true" : "false") : std::to_string(value);
    }
    return out;
}

std::string Disassembly::profile() const
{
    return std::string(stage == Stage::Vertex ? "vs_" : "ps_") + std::to_string(major) + "_" + std::to_string(minor);
}

std::string Disassembly::text() const
{
    std::string out = profile();
    out += "\n";
    for (const Instruction& instruction : instructions) {
        out += instruction.text();
        out += "\n";
    }
    return out;
}

Result<Disassembly> disassemble(ByteSpan tokens)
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
        Disassembly out;
        out.stage = kind == 0xFFFE ? Stage::Vertex : Stage::Pixel;
        out.major = static_cast<u8>((version >> 8) & 0xFF);
        out.minor = static_cast<u8>(version & 0xFF);

        u64 at = 4;
        bool ended = false;
        while (at + 4 <= tokens.size()) {
            const u32 token = readU32(tokens, at);
            at += 4;
            if (token == kEndToken) {
                ended = true;
                break;
            }
            const u16 opcode = static_cast<u16>(token & 0xFFFF);
            if (opcode == kCommentOpcode) {
                const u64 length = static_cast<u64>((token >> 16) & 0x7FFF) * 4;
                if (at + length > tokens.size()) {
                    return Error("comment block runs past the end of the token stream");
                }
                at += length;
                continue;
            }
            u64 parameters = (token >> 24) & 0xF;
            if (out.major < 2) {
                parameters = 0;
                while (at + parameters * 4 + 4 <= tokens.size() &&
                       (readU32(tokens, at + parameters * 4) & 0x80000000u) != 0) {
                    ++parameters;
                }
            }
            const u64 end = at + parameters * 4;
            if (end > tokens.size()) {
                return Error("instruction runs past the end of the token stream");
            }

            Instruction instruction;
            instruction.opcode = opcode;
            instruction.name = opcodeName(opcode);
            if (opcode == op::kIfc || opcode == op::kBreakc || opcode == op::kSetp) {
                instruction.comparison = static_cast<Comparison>((token >> 16) & 0x7u);
                instruction.name += comparisonName(instruction.comparison);
            } else if (opcode == op::kTexLd) {
                instruction.name += textureLoadSuffix(token);
            }
            const bool predicated = ((token >> 28) & 1u) != 0;
            u8 modifiers = 0;

            if (opcode == op::kDcl && parameters >= 2) {
                const u32 usage = readU32(tokens, at);
                at += 4;
                Operand destination = readOperand(tokens, at, true, out.major, out.stage, &modifiers);
                if (destination.type == RegisterType::Sampler) {
                    instruction.sampler = static_cast<SamplerKind>((usage >> 27) & 0xF);
                    instruction.name += std::string("_") + samplerSuffix(*instruction.sampler);
                    destination.writeMask = 0xF; // a sampler names no components
                } else if (out.stage == Stage::Vertex || out.major >= 3) {
                    InputDeclaration input;
                    input.usage = static_cast<InputUsage>(usage & 0x1F);
                    input.usageIndex = static_cast<u8>((usage >> 16) & 0xF);
                    input.registerIndex = destination.index;
                    instruction.input = input;
                    instruction.name += std::string("_") + inputUsageName(input.usage);
                    if (input.usageIndex != 0) {
                        instruction.name += std::to_string(input.usageIndex);
                    }
                }
                instruction.operands.push_back(destination);
            } else if (opcode == op::kDef || opcode == op::kDefI || opcode == op::kDefB) {
                Operand destination = readOperand(tokens, at, true, out.major, out.stage, &modifiers);
                destination.writeMask = 0xF; // a definition names the whole register
                instruction.operands.push_back(destination);
                while (at < end) {
                    const u32 value = readU32(tokens, at);
                    at += 4;
                    if (opcode == op::kDef) {
                        instruction.constants.push_back(asFloat(value));
                    } else {
                        instruction.integers.push_back(static_cast<i32>(value));
                    }
                }
            } else if (parameters > 0) {
                if (writesResult(opcode)) {
                    instruction.operands.push_back(readOperand(tokens, at, true, out.major, out.stage, &modifiers));
                }
                if (predicated && at < end) {
                    instruction.predicate = readOperand(tokens, at, false, out.major, out.stage);
                }
                while (at < end) {
                    instruction.operands.push_back(readOperand(tokens, at, false, out.major, out.stage));
                }
            }

            instruction.saturate = (modifiers & 1u) != 0;
            instruction.partialPrecision = (modifiers & 2u) != 0;
            instruction.centroid = (modifiers & 4u) != 0;
            if (instruction.saturate) {
                instruction.name += "_sat";
            }
            if (instruction.partialPrecision) {
                instruction.name += "_pp";
            }
            if (instruction.centroid) {
                instruction.name += "_centroid";
            }
            at = end;
            out.instructions.push_back(std::move(instruction));
        }
        if (!ended) {
            return Error("token stream has no end token");
        }
        return out;
    } catch (const ReadError& error) {
        return Error(error.what());
    }
}

} // namespace th::shader
