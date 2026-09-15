// The DirectX 9 token stream read back as text: synthetic streams for every
// shape a token can take, the programs of the game for the facts their
// structure carries, and - where the machine has the D3DX runtime - the
// listing of that runtime as an independent reading of the same bytes.
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/shader/shader.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

constexpr u32 kVertexVersion = 0xFFFE0200;
constexpr u32 kPixelVersion = 0xFFFF0200;
constexpr u32 kEnd = 0x0000FFFF;
constexpr u32 kIdentitySwizzle = 0xE4; // w z y x, two bits each

/// Three bits of the register type sit at 28 and two more at 11.
u32 registerBits(u32 type)
{
    return ((type & 7u) << 28) | (((type >> 3) & 3u) << 11);
}

u32 opToken(u16 opcode, u32 parameters, u32 extra = 0)
{
    return static_cast<u32>(opcode) | (parameters << 24) | extra;
}

u32 destination(u32 type, u32 index, u32 mask = 0xF, u32 modifiers = 0)
{
    return 0x80000000u | registerBits(type) | index | (mask << 16) | (modifiers << 20);
}

u32 source(u32 type, u32 index, u32 swizzle = kIdentitySwizzle, u32 modifier = 0, bool relative = false)
{
    return 0x80000000u | registerBits(type) | index | (swizzle << 16) | (modifier << 24) | (relative ? (1u << 13) : 0u);
}

u32 floatBits(f32 value)
{
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

Bytes streamOf(const std::vector<u32>& tokens)
{
    Bytes out(tokens.size() * 4);
    for (size_t i = 0; i < tokens.size(); ++i) {
        std::memcpy(out.data() + i * 4, &tokens[i], 4);
    }
    return out;
}

/// The instructions of a listing as text, one line each.
std::vector<std::string> lines(const shader::Disassembly& code)
{
    std::vector<std::string> out;
    for (const shader::Instruction& instruction : code.instructions) {
        out.push_back(instruction.text());
    }
    return out;
}

/// The texld that reads the given sampler, or null.
const shader::Instruction* textureLoad(const shader::Disassembly& code, u16 sampler)
{
    for (const shader::Instruction& instruction : code.instructions) {
        if (std::string(shader::opcodeName(instruction.opcode)) != "texld" || instruction.operands.size() < 3) {
            continue;
        }
        const shader::Operand& last = instruction.operands.back();
        if (last.type == shader::RegisterType::Sampler && last.index == sampler) {
            return &instruction;
        }
    }
    return nullptr;
}

/// The only instruction of that mnemonic, or null when there is none or more
/// than one.
const shader::Instruction* onlyOne(const shader::Disassembly& code, const std::string& name)
{
    const shader::Instruction* found = nullptr;
    for (const shader::Instruction& instruction : code.instructions) {
        if (shader::opcodeName(instruction.opcode) != name) {
            continue;
        }
        if (found != nullptr) {
            return nullptr;
        }
        found = &instruction;
    }
    return found;
}

/// Does the source read that register through that one component?
bool reads(const shader::Operand& operand, shader::RegisterType type, u16 index, const char* component)
{
    if (operand.destination || operand.type != type || operand.index != index) {
        return false;
    }
    const std::string text = operand.text();
    const size_t dot = text.find('.');
    return dot != std::string::npos && text.substr(dot + 1) == component;
}

/// Every program of the system pack by "<stage> <name>".
std::map<std::string, shader::Program> programsOf(const container::Pack& pack)
{
    std::map<std::string, shader::Program> out;
    const shader::ShaderLoader loader(pack);
    for (const container::AssetRecord* record : loader.programs()) {
        Result<shader::Program> program = loader.loadProgram(*record);
        REQUIRE(program);
        const std::string key = std::string(shader::stageName(program->stage)) + " " + program->name;
        out.emplace(key, std::move(*program));
    }
    return out;
}

} // namespace

TEST_CASE("a vertex token stream reads back as its instructions", "[shader][disasm]")
{
    const Bytes stream = streamOf({
        kVertexVersion,
        // def c0, 1, 0, -0.5, 765.005859
        opToken(81, 5),
        destination(2, 0),
        floatBits(1.0f),
        floatBits(0.0f),
        floatBits(-0.5f),
        floatBits(765.005859f),
        // dcl_position v0, dcl_texcoord1 v2
        opToken(31, 2),
        0x80000000u,
        destination(1, 0),
        opToken(31, 2),
        0x80000000u | 5u | (1u << 16),
        destination(1, 2),
        // mad r0.xyz, r1.yzxw, r2.zxyw, -r3
        opToken(4, 4),
        destination(0, 0, 0x7),
        source(0, 1, 0xC9),
        source(0, 2, 0xD2),
        source(0, 3, kIdentitySwizzle, 1),
        // mova a0.xyz, r0
        opToken(46, 2),
        destination(3, 0, 0x7),
        source(0, 0),
        // dp4 r0.x, c40[a0.y], v0
        opToken(9, 4),
        destination(0, 0, 0x1),
        source(2, 40, kIdentitySwizzle, 0, true),
        source(3, 0, 0x55),
        source(1, 0),
        // mov_sat oPos, r0
        opToken(1, 2),
        destination(4, 0, 0xF, 1),
        source(0, 0),
        // mov oT0.xy, v1
        opToken(1, 2),
        destination(6, 0, 0x3),
        source(1, 1),
        kEnd,
    });

    const Result<shader::Disassembly> code = shader::disassemble(ByteSpan(stream));
    REQUIRE(code);
    CHECK(code->stage == shader::Stage::Vertex);
    CHECK(code->profile() == "vs_2_0");
    CHECK(lines(*code) == std::vector<std::string>{
                              "def c0, 1, 0, -0.5, 765.005859",
                              "dcl_position v0",
                              "dcl_texcoord1 v2",
                              "mad r0.xyz, r1.yzxw, r2.zxyw, -r3",
                              "mova a0.xyz, r0",
                              "dp4 r0.x, c40[a0.y], v0",
                              "mov_sat oPos, r0",
                              "mov oT0.xy, v1",
                          });
    // and the structure behind the text
    const shader::Instruction& def = code->instructions[0];
    REQUIRE(def.constants.size() == 4);
    CHECK(def.constants[2] == Approx(-0.5f));
    CHECK(def.operands.front().type == shader::RegisterType::Const);
    REQUIRE(code->instructions[1].input);
    CHECK(code->instructions[1].input->usage == shader::InputUsage::Position);
    REQUIRE(code->instructions[2].input);
    CHECK(code->instructions[2].input->usage == shader::InputUsage::TexCoord);
    CHECK(code->instructions[2].input->usageIndex == 1);
    const shader::Instruction& mad = code->instructions[3];
    CHECK(mad.operands.front().writeMask == 0x7);
    CHECK(mad.operands.back().modifier == shader::SourceModifier::Negate);
    CHECK(mad.operands[1].swizzle == std::array<u8, 4>{1, 2, 0, 3});
    const shader::Instruction& indexed = code->instructions[5];
    CHECK(indexed.operands[1].relative);
    CHECK(indexed.operands[1].relativeComponent == 1);
    CHECK(code->instructions[6].saturate);
    CHECK(code->text().rfind("vs_2_0\n", 0) == 0);
}

TEST_CASE("a pixel token stream reads back with its samplers and branches", "[shader][disasm]")
{
    const Bytes stream = streamOf({
        kPixelVersion,
        // dcl t0.xy with the centroid modifier, dcl v0
        opToken(31, 2),
        0x80000000u,
        destination(3, 0, 0x3, 4),
        opToken(31, 2),
        0x80000000u,
        destination(1, 0),
        // dcl_2d s0, dcl_cube s1
        opToken(31, 2),
        0x80000000u | (2u << 27),
        destination(10, 0, 0),
        opToken(31, 2),
        0x80000000u | (3u << 27),
        destination(10, 1, 0),
        // texld r0, t0, s0
        opToken(66, 3),
        destination(0, 0),
        source(3, 0),
        source(10, 0),
        // texldd r1, t0, s1, r2, r3
        opToken(93, 5),
        destination(0, 1),
        source(3, 0),
        source(10, 1),
        source(0, 2),
        source(0, 3),
        // texldl r4, r0, s0
        opToken(95, 3),
        destination(0, 4),
        source(0, 0),
        source(10, 0),
        // defi i0, 4, 0, 0, 0 and a rep block
        opToken(48, 5),
        destination(7, 0),
        4u,
        0u,
        0u,
        0u,
        opToken(38, 1),
        source(7, 0),
        opToken(39, 0),
        // if_gt r0.x, r1.x ... endif
        opToken(41, 2, 1u << 16),
        source(0, 0, 0x00),
        source(0, 1, 0x00),
        opToken(43, 0),
        // the source modifiers the language spells
        opToken(1, 2),
        destination(0, 5),
        source(0, 6, kIdentitySwizzle, 6),
        opToken(1, 2),
        destination(0, 5),
        source(0, 6, kIdentitySwizzle, 4),
        opToken(1, 2),
        destination(0, 5),
        source(0, 6, kIdentitySwizzle, 11),
        // mov oC0, r0 and a killed fragment
        opToken(65, 1),
        destination(0, 7),
        opToken(1, 2),
        destination(8, 0),
        source(0, 0),
        kEnd,
    });

    const Result<shader::Disassembly> code = shader::disassemble(ByteSpan(stream));
    REQUIRE(code);
    CHECK(code->stage == shader::Stage::Pixel);
    CHECK(lines(*code) == std::vector<std::string>{
                              "dcl_centroid t0.xy",
                              "dcl v0",
                              "dcl_2d s0",
                              "dcl_cube s1",
                              "texld r0, t0, s0",
                              "texldd r1, t0, s1, r2, r3",
                              "texldl r4, r0, s0",
                              "defi i0, 4, 0, 0, 0",
                              "rep i0",
                              "endrep",
                              "if_gt r0.x, r1.x",
                              "endif",
                              "mov r5, 1-r6",
                              "mov r5, r6_bx2",
                              "mov r5, r6_abs",
                              "texkill r7",
                              "mov oC0, r0",
                          });
    REQUIRE(code->instructions[2].sampler);
    CHECK(*code->instructions[2].sampler == shader::SamplerKind::Plane);
    CHECK(*code->instructions[3].sampler == shader::SamplerKind::Cube);
    CHECK(code->instructions[0].centroid);
    CHECK(code->instructions[10].comparison == shader::Comparison::Greater);
    // register file 3 is the texture coordinate file of a pixel program and
    // the address register of a vertex one
    CHECK(code->instructions[4].operands[1].type == shader::RegisterType::Address);
    CHECK(code->instructions[4].operands[1].text() == "t0");
}

TEST_CASE("a stream that is not a shader or runs past its end is refused by the disassembler", "[shader][disasm]")
{
    CHECK_FALSE(shader::disassemble(ByteSpan(streamOf({0x12345678, kEnd}))));
    CHECK_FALSE(shader::disassemble(ByteSpan(streamOf({kVertexVersion}))));                      // no end token
    CHECK_FALSE(shader::disassemble(ByteSpan(streamOf({kVertexVersion, opToken(1, 4), kEnd})))); // runs past the end
    Bytes odd = streamOf({kVertexVersion, kEnd});
    odd.pop_back();
    CHECK_FALSE(shader::disassemble(ByteSpan(odd)));
    // a comment block is walked over, not read
    const Bytes withComment = streamOf(
        {kPixelVersion, 0xFFFE | (2u << 16), 0x42, 0x43, opToken(1, 2), destination(8, 0), source(2, 0), kEnd});
    const Result<shader::Disassembly> code = shader::disassemble(ByteSpan(withComment));
    REQUIRE(code);
    CHECK(lines(*code) == std::vector<std::string>{"mov oC0, c0"});
}

TEST_CASE("the listings of the material programs carry the facts their classes stand on", "[shader][disasm][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources/System.psp");
    REQUIRE(pack);
    const std::map<std::string, shader::Program> programs = programsOf(*pack);

    // Metal: one highlight, raised to the exponent in x of its own settings
    REQUIRE(programs.count("pixel Metal") == 1);
    const Result<shader::Disassembly> metal = shader::disassemble(ByteSpan(programs.at("pixel Metal").byteCode));
    REQUIRE(metal);
    const shader::Instruction* power = onlyOne(*metal, "pow");
    REQUIRE(power != nullptr);
    REQUIRE(power->operands.size() == 3);
    CHECK(reads(power->operands[2], shader::RegisterType::Const, 11, "x"));

    // the normal map goes into s1 and is read through green and alpha, which
    // is what makes the maps of the game two channel
    const shader::Instruction* normal = textureLoad(*metal, 1);
    REQUIRE(normal != nullptr);
    const u16 normalRegister = normal->operands.front().index;
    std::vector<std::string> readComponents;
    bool afterLoad = false;
    for (const shader::Instruction& instruction : metal->instructions) {
        if (&instruction == normal) {
            afterLoad = true;
            continue;
        }
        if (!afterLoad) {
            continue;
        }
        for (size_t i = 1; i < instruction.operands.size(); ++i) {
            const shader::Operand& operand = instruction.operands[i];
            if (operand.type != shader::RegisterType::Temp || operand.index != normalRegister) {
                continue;
            }
            const std::string text = operand.text();
            const size_t dot = text.find('.');
            readComponents.push_back(dot == std::string::npos ? std::string("-") : text.substr(dot + 1));
        }
        if (readComponents.size() >= 2) {
            break;
        }
    }
    REQUIRE(readComponents.size() >= 2);
    CHECK(readComponents[0] == "y");
    CHECK(readComponents[1] == "w");

    // the fresnel of the class: one lrp between the two components of the
    // same settings the exponent came from
    const shader::Instruction* fresnel = onlyOne(*metal, "lrp");
    REQUIRE(fresnel != nullptr);
    REQUIRE(fresnel->operands.size() == 4);
    CHECK(reads(fresnel->operands[2], shader::RegisterType::Const, 11, "z"));
    CHECK(reads(fresnel->operands[3], shader::RegisterType::Const, 11, "y"));

    // the mask goes into s2: blue scales the reflection, green the highlight,
    // red is the alpha the material is drawn with
    const shader::Instruction* mask = textureLoad(*metal, 2);
    const shader::Instruction* cube = textureLoad(*metal, 3);
    const shader::Instruction* specular = textureLoad(*metal, 4);
    REQUIRE(mask != nullptr);
    REQUIRE(cube != nullptr);
    REQUIRE(specular != nullptr);
    const u16 maskRegister = mask->operands.front().index;
    size_t reflection = 0;
    size_t highlight = 0;
    size_t alpha = 0;
    for (const shader::Instruction& instruction : metal->instructions) {
        if (std::string(shader::opcodeName(instruction.opcode)) != "mul" || instruction.operands.size() != 3) {
            continue;
        }
        const shader::Operand& a = instruction.operands[1];
        const shader::Operand& b = instruction.operands[2];
        for (const auto& [one, other] : {std::pair{&a, &b}, std::pair{&b, &a}}) {
            if (!reads(*one, shader::RegisterType::Temp, maskRegister, "z") &&
                !reads(*one, shader::RegisterType::Temp, maskRegister, "y") &&
                !reads(*one, shader::RegisterType::Temp, maskRegister, "x")) {
                continue;
            }
            const std::string component = one->text().substr(one->text().find('.') + 1);
            if (component == "z" && other->index == cube->operands.front().index) {
                ++reflection;
            } else if (component == "y" && other->index == specular->operands.front().index) {
                ++highlight;
            } else if (component == "x" && other->type == shader::RegisterType::Input && other->text() == "v0.w") {
                ++alpha;
            }
        }
    }
    CHECK(reflection == 1);
    CHECK(highlight == 1);
    CHECK(alpha == 1);
    // and the alpha reaches the target: the last instruction writes oC0 whole
    const shader::Instruction& last = metal->instructions.back();
    CHECK(last.operands.front().type == shader::RegisterType::ColorOut);
    CHECK(last.operands.front().writeMask == 0xF);

    // Relief: the same highlight against its own settings, and the offset of
    // the uv it takes its name from
    REQUIRE(programs.count("pixel Relief") == 1);
    const Result<shader::Disassembly> relief = shader::disassemble(ByteSpan(programs.at("pixel Relief").byteCode));
    REQUIRE(relief);
    const shader::Instruction* reliefPower = onlyOne(*relief, "pow");
    REQUIRE(reliefPower != nullptr);
    CHECK(reads(reliefPower->operands[2], shader::RegisterType::Const, 10, "x"));
    size_t offsetY = 0;
    size_t offsetZ = 0;
    for (const shader::Instruction& instruction : relief->instructions) {
        for (const shader::Operand& operand : instruction.operands) {
            offsetY += reads(operand, shader::RegisterType::Const, 10, "y") ? 1 : 0;
            offsetZ += reads(operand, shader::RegisterType::Const, 10, "z") ? 1 : 0;
        }
    }
    CHECK(offsetY >= 1);
    CHECK(offsetZ >= 1);

    // Fill: one instruction, the colour of the record straight to the target
    REQUIRE(programs.count("pixel Fill") == 1);
    const Result<shader::Disassembly> fill = shader::disassemble(ByteSpan(programs.at("pixel Fill").byteCode));
    REQUIRE(fill);
    CHECK(lines(*fill) == std::vector<std::string>{"mov oC0, c0"});

    // Default: the family of the unlit class reads one map and no light
    REQUIRE(programs.count("pixel Default") == 1);
    const Result<shader::Disassembly> unlit = shader::disassemble(ByteSpan(programs.at("pixel Default").byteCode));
    REQUIRE(unlit);
    CHECK(lines(*unlit) == std::vector<std::string>{"dcl t0.xy", "dcl_2d s0", "texld r0, t0, s0",
                                                    "mul r0.w, r0.w, c10.w", "mov oC0, r0"});
    REQUIRE(programs.count("vertex Default") == 1);
    const Result<shader::Disassembly> unlitVertex =
        shader::disassemble(ByteSpan(programs.at("vertex Default").byteCode));
    REQUIRE(unlitVertex);
    std::set<u16> defined; // the constants the program states itself
    for (const shader::Instruction& instruction : unlitVertex->instructions) {
        if (std::string(shader::opcodeName(instruction.opcode)) == "def" && !instruction.operands.empty()) {
            defined.insert(instruction.operands.front().index);
        }
    }
    for (const shader::Instruction& instruction : unlitVertex->instructions) {
        // the lights of every lit family sit in c0 to c7, the fog and the
        // matrices from c8 on; this one reads nothing below c8 it did not
        // state itself
        for (const shader::Operand& operand : instruction.operands) {
            if (operand.type == shader::RegisterType::Const && !operand.destination &&
                defined.count(operand.index) == 0) {
                INFO(instruction.text());
                CHECK(operand.index >= 8);
            }
        }
    }
}

TEST_CASE("every program of the system pack disassembles", "[shader][disasm][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources/System.psp");
    REQUIRE(pack);
    const shader::ShaderLoader loader(*pack);
    size_t total = 0;
    size_t instructions = 0;
    for (const container::AssetRecord* record : loader.programs()) {
        Result<shader::Program> program = loader.loadProgram(*record);
        REQUIRE(program);
        INFO(program->chunk << " " << program->name);
        const Result<shader::Disassembly> code = shader::disassemble(ByteSpan(program->byteCode));
        REQUIRE(code);
        CHECK(code->profile() == program->code.profile());
        // every mnemonic is one the table knows and every line carries its
        // operands
        for (const shader::Instruction& instruction : code->instructions) {
            INFO(instruction.text());
            CHECK(std::string(shader::opcodeName(instruction.opcode)) != "?");
            CHECK_FALSE(instruction.text().empty());
            CHECK(instruction.text().find("  ") == std::string::npos);
        }
        instructions += code->instructions.size();
        ++total;
    }
    CHECK(total == 145);
    CHECK(instructions > 6000);
}

#ifdef _WIN32
namespace {

/// The disassembly of the D3DX runtime of DirectX, loaded while the test runs
/// so that nothing of the project links against it. ID3DXBuffer holds Release,
/// GetBufferPointer and GetBufferSize at the entries 2, 3 and 4 of its table.
struct BufferVTable
{
    void* queryInterface;
    void* addRef;
    unsigned long(__stdcall* release)(void*);
    void*(__stdcall* pointer)(void*);
    unsigned long(__stdcall* size)(void*);
};

struct Buffer
{
    BufferVTable* table;
};

using DisassembleShader = long(__stdcall*)(const void*, int, const char*, Buffer**);

std::string oracleText(DisassembleShader disassemble, ByteSpan code)
{
    Buffer* buffer = nullptr;
    if (disassemble(code.data(), 0, nullptr, &buffer) != 0 || buffer == nullptr) {
        return std::string();
    }
    const char* text = static_cast<const char*>(buffer->table->pointer(buffer));
    std::string out(text, buffer->table->size(buffer));
    buffer->table->release(buffer);
    while (!out.empty() && out.back() == '\0') {
        out.pop_back(); // the buffer carries the terminator inside its size
    }
    return out;
}

/// The lines that carry instructions: comments and blank lines out, runs of
/// blanks squeezed to one, so that only what the text says is compared.
std::vector<std::string> meaningfulLines(const std::string& text)
{
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t stop = text.find('\n', at);
        std::string line = text.substr(at, stop == std::string::npos ? std::string::npos : stop - at);
        at = stop == std::string::npos ? text.size() + 1 : stop + 1;
        std::string squeezed;
        bool blank = true;
        for (const char c : line) {
            const bool space = c == ' ' || c == '\t' || c == '\r';
            if (space) {
                if (!blank && !squeezed.empty()) {
                    squeezed += ' ';
                }
                blank = true;
                continue;
            }
            blank = false;
            squeezed += c;
        }
        while (!squeezed.empty() && squeezed.back() == ' ') {
            squeezed.pop_back();
        }
        if (squeezed.empty() || squeezed.rfind("//", 0) == 0) {
            continue;
        }
        out.push_back(squeezed);
    }
    return out;
}

} // namespace

TEST_CASE("the listing of every program matches the one the D3DX runtime writes", "[shader][disasm][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const HMODULE library = LoadLibraryW(L"d3dx9_43.dll");
    if (library == nullptr) {
        SKIP("d3dx9_43.dll is not on this machine, so there is nothing to compare against");
    }
    const auto oracle =
        reinterpret_cast<DisassembleShader>(reinterpret_cast<void*>(GetProcAddress(library, "D3DXDisassembleShader")));
    if (oracle == nullptr) {
        FreeLibrary(library);
        SKIP("d3dx9_43.dll carries no D3DXDisassembleShader");
    }

    Result<container::Pack> pack = container::Pack::open(root / "Resources/System.psp");
    REQUIRE(pack);
    const shader::ShaderLoader loader(*pack);
    size_t compared = 0;
    for (const container::AssetRecord* record : loader.programs()) {
        Result<shader::Program> program = loader.loadProgram(*record);
        REQUIRE(program);
        INFO(program->chunk << " " << program->name);
        const Result<shader::Disassembly> code = shader::disassemble(ByteSpan(program->byteCode));
        REQUIRE(code);
        const std::vector<std::string> theirs = meaningfulLines(oracleText(oracle, ByteSpan(program->byteCode)));
        const std::vector<std::string> ours = meaningfulLines(code->text());
        REQUIRE_FALSE(theirs.empty());
        REQUIRE(ours.size() == theirs.size());
        for (size_t i = 0; i < ours.size(); ++i) {
            INFO("line " << i << ": " << ours[i] << "  |  " << theirs[i]);
            CHECK(ours[i] == theirs[i]);
        }
        ++compared;
    }
    CHECK(compared == 145);
    FreeLibrary(library);
}
#endif
