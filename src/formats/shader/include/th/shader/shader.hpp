#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The shader records of the system pack: vertex and pixel programs as the
// DirectX 9 byte code the PC build runs, the console build of the same
// program beside it, and the HLSL include files the programs were built with.
namespace th::shader {

/// Record classes of the main asset list that hold shader resources.
namespace recordClass {
inline constexpr std::array<u8, 4> kVertexShader{2, 0, 65, 0}; // VS: a vertex program
inline constexpr std::array<u8, 4> kPixelShader{3, 0, 65, 0};  // PS: a pixel program
inline constexpr std::array<u8, 4> kInclude{187, 0, 65, 0};    // IS: an HLSL include text

[[nodiscard]] inline bool isProgram(const std::array<u8, 4>& flag)
{
    return flag == kVertexShader || flag == kPixelShader;
}

[[nodiscard]] inline bool isInclude(const std::array<u8, 4>& flag)
{
    return flag == kInclude;
}

[[nodiscard]] inline bool isShaderResource(const std::array<u8, 4>& flag)
{
    return isProgram(flag) || isInclude(flag);
}
} // namespace recordClass

/// Field ids of a program record. Both source paths name the same file; the
/// sizes repeat the lengths of the two blobs stored in the list of field 1.
namespace programField {
inline constexpr u32 kByteCodeSize = 61;        // i32, equals payload 60 and the length of blob 61
inline constexpr u32 kConsoleSize = 66;         // i32, equals payload 65 and the length of blob 66
inline constexpr u32 kSourcePath = 62;          // "VS\Metal.fva", "PS\Metal.fpa"
inline constexpr u32 kSecondSourcePath = 67;    // the same path again
inline constexpr u32 kPayload = 1;              // list {60, 61, 65, 66}
inline constexpr u32 kPayloadByteCodeSize = 60; // i32
inline constexpr u32 kPayloadByteCode = 61;     // DirectX 9 token stream
inline constexpr u32 kPayloadConsoleSize = 65;  // i32
inline constexpr u32 kPayloadConsole = 66;      // big-endian console build
} // namespace programField

/// Field ids of an include record.
namespace includeField {
inline constexpr u32 kText = 50; // i32 length + HLSL source
}

enum class Stage : u8
{
    Vertex,
    Pixel
};

[[nodiscard]] const char* stageName(Stage stage);

/// Register file a constant lives in, as the constant table spells it.
enum class RegisterSet : u8
{
    Bool = 0,
    Int4 = 1,
    Float4 = 2,
    Sampler = 3
};

[[nodiscard]] const char* registerSetName(RegisterSet set);

/// Shape of a constant.
enum class ParameterClass : u8
{
    Scalar = 0,
    Vector = 1,
    MatrixRows = 2,
    MatrixColumns = 3,
    Object = 4,
    Struct = 5
};

/// Element type of a constant. Objects are the samplers and textures.
enum class ParameterType : u8
{
    Void = 0,
    Bool = 1,
    Int = 2,
    Float = 3,
    String = 4,
    Texture = 5,
    Texture1D = 6,
    Texture2D = 7,
    Texture3D = 8,
    TextureCube = 9,
    Sampler = 10,
    Sampler1D = 11,
    Sampler2D = 12,
    Sampler3D = 13,
    SamplerCube = 14
};

[[nodiscard]] const char* parameterClassName(ParameterClass value);
[[nodiscard]] const char* parameterTypeName(ParameterType value);

struct StructMember;

/// Type of a constant: a scalar, a vector of `columns`, a matrix of `rows` x
/// `columns`, a sampler, or a struct of `members`; `elements` > 1 for arrays.
struct ConstantType
{
    ParameterClass parameterClass = ParameterClass::Scalar;
    ParameterType type = ParameterType::Void;
    u16 rows = 0;
    u16 columns = 0;
    u16 elements = 0;
    std::vector<StructMember> members;

    /// HLSL spelling: "float3", "float3x4[60]", "samplerCUBE",
    /// "struct{float4 Color, float3 Pos, float4 Att}[5]".
    [[nodiscard]] std::string text() const;
};

struct StructMember
{
    std::string name;
    ConstantType type;
};

/// One entry of the constant table: the name the source gave a constant, the
/// registers it occupies and its type.
struct Constant
{
    std::string name;
    RegisterSet registerSet = RegisterSet::Float4;
    u16 registerIndex = 0;
    u16 registerCount = 0;
    ConstantType type;
    /// Default value when the table stores one, registerCount * 4 floats; the
    /// shaders of the game store none.
    std::vector<f32> defaultValue;

    [[nodiscard]] bool isSampler() const { return registerSet == RegisterSet::Sampler; }
    /// "c19", "s0", "b1", "i2".
    [[nodiscard]] std::string registerName() const;
};

/// The CTAB comment block the HLSL compiler leaves in the byte code.
struct ConstantTable
{
    u32 version = 0;                 // the version token, 0xFFFE0200 for vs_2_0
    std::string target;              // "vs_2_0"
    std::string creator;             // the compiler
    u32 flags = 0;                   // compile flags: 0x8 row-major matrices, 0x100 no preshader
    std::vector<Constant> constants; // in table order, which the compiler keeps alphabetical

    [[nodiscard]] const Constant* find(std::string_view name) const;
};

/// Declaration usage of a vertex shader input register.
enum class InputUsage : u8
{
    Position = 0,
    BlendWeight = 1,
    BlendIndices = 2,
    Normal = 3,
    PointSize = 4,
    TexCoord = 5,
    Tangent = 6,
    Binormal = 7,
    TessFactor = 8,
    PositionT = 9,
    Color = 10,
    Fog = 11,
    Depth = 12,
    Sample = 13
};

[[nodiscard]] const char* inputUsageName(InputUsage usage);

/// One `dcl_<usage>` of a vertex program: the vertex element it reads.
struct InputDeclaration
{
    InputUsage usage = InputUsage::Position;
    u8 usageIndex = 0;
    u16 registerIndex = 0; // v#
};

enum class SamplerKind : u8
{
    Unknown = 0,
    Plane = 2,
    Cube = 3,
    Volume = 4
};

[[nodiscard]] const char* samplerKindName(SamplerKind kind);

/// One `dcl_2d s#` / `dcl_cube s#` of a pixel program.
struct SamplerDeclaration
{
    u16 registerIndex = 0; // s#
    SamplerKind kind = SamplerKind::Unknown;
};

/// What a DirectX 9 token stream says about itself without running it.
struct ByteCode
{
    Stage stage = Stage::Vertex;
    u8 major = 0;
    u8 minor = 0;
    std::optional<ConstantTable> constantTable;
    std::vector<InputDeclaration> inputs;     // vertex programs
    std::vector<SamplerDeclaration> samplers; // pixel programs
    /// Instructions other than declarations, constant definitions and comments.
    u32 instructions = 0;
    /// texld and its variants.
    u32 textureLoads = 0;

    /// "vs_2_0".
    [[nodiscard]] std::string profile() const;
    [[nodiscard]] bool declaresInput(InputUsage usage) const;
};

/// Reads the token stream: the version, every declaration, the counts and the
/// constant table. Fails on a stream that does not start with a version token
/// or runs past its end.
[[nodiscard]] Result<ByteCode> parseByteCode(ByteSpan tokens);

/// Reads a constant table from the bytes that follow the "CTAB" tag.
[[nodiscard]] Result<ConstantTable> parseConstantTable(ByteSpan table);

/// Register file an operand names. The numbers are the ones the token stream
/// spells; three bits sit at 28 and two more at 11.
enum class RegisterType : u8
{
    Temp = 0,         // r
    Input = 1,        // v
    Const = 2,        // c
    Address = 3,      // a on a vertex program, t (a texture coordinate) on a pixel one
    RasterOut = 4,    // oPos, oFog, oPts
    AttributeOut = 5, // oD
    TextureOut = 6,   // oT
    ConstInt = 7,     // i
    ColorOut = 8,     // oC
    DepthOut = 9,     // oDepth
    Sampler = 10,     // s
    Const2 = 11,      // c, the second bank
    Const3 = 12,
    Const4 = 13,
    ConstBool = 14,   // b
    Loop = 15,        // aL
    TempFloat16 = 16, // half precision temporary
    Misc = 17,        // vPos, vFace
    Label = 18,       // l
    Predicate = 19    // p
};

/// What a source operand does to the value it reads before the instruction
/// sees it. Only the sign is used by the shaders of the game.
enum class SourceModifier : u8
{
    None = 0,
    Negate = 1,     // -r0
    Bias = 2,       // r0_bias
    BiasNegate = 3, // -r0_bias
    Sign = 4,       // r0_bx2
    SignNegate = 5,
    Complement = 6, // 1-r0
    X2 = 7,         // r0_x2
    X2Negate = 8,
    DivideByZ = 9, // r0_dz
    DivideByW = 10,
    Abs = 11, // r0_abs
    AbsNegate = 12,
    Not = 13 // !p0
};

/// Comparison an if, break or setp carries.
enum class Comparison : u8
{
    None = 0,
    Greater = 1,
    Equal = 2,
    GreaterEqual = 3,
    Less = 4,
    NotEqual = 5,
    LessEqual = 6
};

/// One operand of an instruction. A destination writes the components of
/// `writeMask`, a source reads them through `swizzle`.
struct Operand
{
    RegisterType type = RegisterType::Temp;
    u16 index = 0;
    /// Register file 3 is the address register of a vertex program and the
    /// texture coordinate file of a pixel one, so the operand carries the
    /// stage it was read in.
    Stage stage = Stage::Vertex;
    bool destination = false;
    u8 writeMask = 0xF;                    // bit per component, x to w
    std::array<u8, 4> swizzle{0, 1, 2, 3}; // component read into each slot
    SourceModifier modifier = SourceModifier::None;
    /// The index is an offset from the address register: "c40[a0.y]".
    bool relative = false;
    RegisterType relativeType = RegisterType::Address;
    u16 relativeIndex = 0;
    u8 relativeComponent = 0;

    /// "r0.xyz", "-c11.x", "c40[a0.y]", "oPos".
    [[nodiscard]] std::string text() const;
};

/// One instruction of the stream: its opcode with the modifiers that ride on
/// the name, its operands, and what a declaration or a constant definition
/// carries beyond them.
struct Instruction
{
    u16 opcode = 0;
    std::string name; // mnemonic with its modifiers: "dp3_sat", "dcl_position1"
    bool saturate = false;
    bool partialPrecision = false;
    bool centroid = false;
    Comparison comparison = Comparison::None;
    std::vector<Operand> operands; // destination first
    std::vector<f32> constants;    // def
    std::vector<i32> integers;     // defi and defb
    /// The vertex element a dcl of an input register names.
    std::optional<InputDeclaration> input;
    /// The texture kind a dcl of a sampler names.
    std::optional<SamplerKind> sampler;
    /// The register an instruction is predicated on.
    std::optional<Operand> predicate;

    /// "mad r0.xyz, r1.yzxw, r2.zxyw, -r3".
    [[nodiscard]] std::string text() const;
};

/// A token stream read instruction by instruction.
struct Disassembly
{
    Stage stage = Stage::Vertex;
    u8 major = 0;
    u8 minor = 0;
    std::vector<Instruction> instructions;

    [[nodiscard]] std::string profile() const;
    /// The listing: the profile and one line per instruction, comment blocks
    /// left out.
    [[nodiscard]] std::string text() const;
};

/// Mnemonic of an opcode, "?" for a number no shader model spells.
[[nodiscard]] const char* opcodeName(u16 opcode);

/// "temp", "input", "const", "sampler" and the rest of the register files.
[[nodiscard]] const char* registerTypeName(RegisterType type);

/// "negate", "bias", "abs"; "none" for a source read as it stands.
[[nodiscard]] const char* sourceModifierName(SourceModifier modifier);

/// Reads every instruction of a token stream. Comment blocks (the constant
/// table among them) are skipped; a stream that runs past its end, or holds
/// no version or end token, is refused.
[[nodiscard]] Result<Disassembly> disassemble(ByteSpan tokens);

/// Header of the second blob of a program record: big-endian, a magic of
/// 0x102A1101 on vertex and 0x102A1100 on pixel programs, then two part sizes
/// that add up to the blob and a zero. The names of the same constants and
/// the target "vs_3_0" / "ps_3_0" follow inside, so it is the build of the
/// same program for the console release of the game.
struct ConsoleHeader
{
    u32 magic = 0;
    u32 firstPart = 0;
    u32 secondPart = 0;
    u32 reserved = 0;

    static constexpr u32 kVertexMagic = 0x102A1101;
    static constexpr u32 kPixelMagic = 0x102A1100;
    static constexpr u64 kSize = 16;

    [[nodiscard]] bool consistent(Stage stage, u64 blobSize) const;
};

/// One vertex or pixel program record.
struct Program
{
    std::string chunk;
    std::string name;
    Stage stage = Stage::Vertex;
    std::string sourcePath;       // field 62
    std::string secondSourcePath; // field 67
    Bytes byteCode;               // the DirectX 9 token stream
    Bytes consoleBuild;           // the big-endian console build
    ByteCode code;
    ConsoleHeader console;
};

/// One include record: an HLSL text the programs share.
struct Include
{
    std::string chunk;
    std::string name;
    std::string text;
};

/// A declaration found in an include text.
struct Declaration
{
    enum class Kind : u8
    {
        Struct,
        Function,
        Define
    };

    Kind kind = Kind::Struct;
    std::string name;
    std::string type; // return type of a function; empty otherwise
    /// Members of a struct or parameters of a function: (type, name).
    std::vector<std::pair<std::string, std::string>> members;
    std::string value; // the replacement text of a define
};

[[nodiscard]] const char* declarationKindName(Declaration::Kind kind);

/// Scans an HLSL text for struct, function and define declarations. Comments
/// are skipped; the bodies of functions are not read.
[[nodiscard]] std::vector<Declaration> parseIncludeText(std::string_view text);

[[nodiscard]] Result<Program> parseProgram(ByteSpan file, const container::AssetRecord& record);
[[nodiscard]] Result<Include> parseInclude(ByteSpan file, const container::AssetRecord& record);

/// Reads the shader records of one pack. Only the system pack of the game
/// holds any.
class ShaderLoader
{
public:
    explicit ShaderLoader(const container::Pack& pack);

    /// Every program record, in file order.
    [[nodiscard]] std::vector<const container::AssetRecord*> programs() const;
    /// Every include record, in file order.
    [[nodiscard]] std::vector<const container::AssetRecord*> includes() const;

    [[nodiscard]] Result<Program> loadProgram(const container::AssetRecord& record) const;
    [[nodiscard]] Result<Include> loadInclude(const container::AssetRecord& record) const;

    /// The program records whose chunk or name matches, case-insensitively:
    /// a vertex and a pixel program often share one name.
    [[nodiscard]] std::vector<const container::AssetRecord*> find(std::string_view chunkOrName) const;

private:
    const container::Pack& m_pack;
    std::vector<container::AssetRecord> m_records;
};

} // namespace th::shader
