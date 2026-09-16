#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/shader/shader.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// One constant of a synthetic table.
struct ConstantSpec
{
    std::string name;
    u16 registerSet = 2;
    u16 registerIndex = 0;
    u16 registerCount = 1;
    u16 parameterClass = 1; // vector
    u16 type = 3;           // float
    u16 rows = 1;
    u16 columns = 4;
    u16 elements = 1;
    std::vector<std::pair<std::string, ConstantSpec>> members;
    std::vector<f32> defaults;
};

/// Lays a constant table out the way the compiler does: the header, the
/// constant records, then the type records, strings and default values in
/// whatever order, since every reference is an offset.
class TableBuilder
{
public:
    Bytes build(const std::vector<ConstantSpec>& constants, std::string_view target, u32 version)
    {
        m_out = ByteWriter();
        // header: size, creator, version, count, info offset, flags, target
        m_out.u32v(28);
        const u64 creatorAt = m_out.size();
        m_out.u32v(0);
        m_out.u32v(version);
        m_out.u32v(static_cast<u32>(constants.size()));
        m_out.u32v(28);
        m_out.u32v(0x108);
        const u64 targetAt = m_out.size();
        m_out.u32v(0);
        // the constant records, with holes for the offsets filled in below
        std::vector<u64> nameAt;
        std::vector<u64> typeAt;
        std::vector<u64> defaultAt;
        for (const ConstantSpec& constant : constants) {
            nameAt.push_back(m_out.size());
            m_out.u32v(0);
            m_out.u16v(constant.registerSet);
            m_out.u16v(constant.registerIndex);
            m_out.u16v(constant.registerCount);
            m_out.u16v(2);
            typeAt.push_back(m_out.size());
            m_out.u32v(0);
            defaultAt.push_back(m_out.size());
            m_out.u32v(0);
        }
        for (size_t i = 0; i < constants.size(); ++i) {
            m_out.patchU32(nameAt[i], writeString(constants[i].name));
            m_out.patchU32(typeAt[i], writeType(constants[i]));
            if (!constants[i].defaults.empty()) {
                m_out.patchU32(defaultAt[i], static_cast<u32>(m_out.size()));
                for (const f32 value : constants[i].defaults) {
                    m_out.f32v(value);
                }
            }
        }
        m_out.patchU32(creatorAt, writeString("Synthetic compiler"));
        m_out.patchU32(targetAt, writeString(target));
        return m_out.take();
    }

private:
    u32 writeString(std::string_view text)
    {
        const u32 at = static_cast<u32>(m_out.size());
        m_out.bytes(text.data(), text.size());
        m_out.u8v(0);
        while (m_out.size() % 4 != 0) {
            m_out.u8v(0xAB);
        }
        return at;
    }

    u32 writeType(const ConstantSpec& spec)
    {
        // members first, so the record can point at them
        std::vector<std::pair<u32, u32>> memberRefs;
        for (const auto& [name, member] : spec.members) {
            memberRefs.emplace_back(writeString(name), writeType(member));
        }
        u32 memberInfo = 0;
        if (!memberRefs.empty()) {
            memberInfo = static_cast<u32>(m_out.size());
            for (const auto& [name, type] : memberRefs) {
                m_out.u32v(name);
                m_out.u32v(type);
            }
        }
        const u32 at = static_cast<u32>(m_out.size());
        m_out.u16v(spec.parameterClass);
        m_out.u16v(spec.type);
        m_out.u16v(spec.rows);
        m_out.u16v(spec.columns);
        m_out.u16v(spec.elements);
        m_out.u16v(static_cast<u16>(spec.members.size()));
        m_out.u32v(memberInfo);
        return at;
    }

    ByteWriter m_out;
};

/// A shader model 2 token stream: version, the table as a comment, a few
/// declarations and instructions, the end token.
Bytes tokenStream(bool vertex, const Bytes& table, bool withEnd = true)
{
    ByteWriter w;
    w.u32v(vertex ? 0xFFFE0200u : 0xFFFF0200u);
    Bytes comment = {'C', 'T', 'A', 'B'};
    comment.insert(comment.end(), table.begin(), table.end());
    while (comment.size() % 4 != 0) {
        comment.push_back(0);
    }
    w.u32v(0xFFFEu | (static_cast<u32>(comment.size() / 4) << 16));
    w.bytes(comment);
    // a register token: type bits at 28 and 11, the index in the low bits
    const auto reg = [](u32 type, u32 index) {
        return 0x80000000u | ((type & 7u) << 28) | (((type >> 3) & 3u) << 11) | index;
    };
    if (vertex) {
        // dcl_position v0, dcl_normal v1, dcl_texcoord1 v2, dcl_blendweight v3
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 0);
        w.u32v(reg(1, 0));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 3);
        w.u32v(reg(1, 1));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 5 | (1u << 16));
        w.u32v(reg(1, 2));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 1);
        w.u32v(reg(1, 3));
        // def c0, 1, 0, 0, 0 - not an instruction
        w.u32v(81u | (5u << 24));
        w.u32v(reg(2, 0));
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(0);
        // mov oPos, v0 ; mul r0, v1, c0
        w.u32v(1u | (2u << 24));
        w.u32v(reg(4, 0));
        w.u32v(reg(1, 0));
        w.u32v(5u | (3u << 24));
        w.u32v(reg(0, 0));
        w.u32v(reg(1, 1));
        w.u32v(reg(2, 0));
    } else {
        // dcl_2d s0, dcl_cube s1, dcl t0
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | (2u << 27));
        w.u32v(reg(10, 0));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | (3u << 27));
        w.u32v(reg(10, 1));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u);
        w.u32v(reg(3, 0));
        // texld r0, t0, s0 ; texld r1, t0, s1 ; mul oC0, r0, r1
        w.u32v(66u | (3u << 24));
        w.u32v(reg(0, 0));
        w.u32v(reg(3, 0));
        w.u32v(reg(10, 0));
        w.u32v(66u | (3u << 24));
        w.u32v(reg(0, 1));
        w.u32v(reg(3, 0));
        w.u32v(reg(10, 1));
        w.u32v(5u | (3u << 24));
        w.u32v(reg(8, 0));
        w.u32v(reg(0, 0));
        w.u32v(reg(0, 1));
    }
    if (withEnd) {
        w.u32v(0x0000FFFFu);
    }
    return w.take();
}

std::vector<ConstantSpec> vertexConstants()
{
    ConstantSpec camera;
    camera.name = "CameraPos";
    camera.registerIndex = 13;
    camera.columns = 3;
    ConstantSpec matrix;
    matrix.name = "VPM";
    matrix.registerIndex = 9;
    matrix.registerCount = 4;
    matrix.parameterClass = 2;
    matrix.rows = 4;
    matrix.columns = 4;
    ConstantSpec color;
    color.name = "Color";
    ConstantSpec pos;
    pos.name = "Pos";
    pos.columns = 3;
    ConstantSpec lights;
    lights.name = "PL";
    lights.registerIndex = 21;
    lights.registerCount = 15;
    lights.parameterClass = 5;
    lights.type = 0;
    lights.rows = 1;
    lights.columns = 7;
    lights.elements = 5;
    lights.members = {{"Color", color}, {"Pos", pos}};
    ConstantSpec fade;
    fade.name = "Fade";
    fade.registerIndex = 30;
    fade.defaults = {0.5f, 1.0f, 0.0f, 2.0f};
    return {camera, fade, lights, matrix};
}

std::vector<ConstantSpec> pixelConstants()
{
    ConstantSpec diffuse;
    diffuse.name = "DiffuseS";
    diffuse.registerSet = 3;
    diffuse.registerIndex = 0;
    diffuse.parameterClass = 4;
    diffuse.type = 12;
    diffuse.rows = 1;
    diffuse.columns = 1;
    ConstantSpec reflection = diffuse;
    reflection.name = "ReflectionMapS";
    reflection.registerIndex = 1;
    reflection.type = 14;
    ConstantSpec settings;
    settings.name = "LocalSettings";
    settings.registerIndex = 11;
    return {diffuse, settings, reflection};
}

} // namespace

TEST_CASE("a synthetic vertex program yields its declarations, counts and constant table", "[shader]")
{
    const Bytes table = TableBuilder().build(vertexConstants(), "vs_2_0", 0xFFFE0200u);
    const Result<shader::ByteCode> code = shader::parseByteCode(tokenStream(true, table));
    REQUIRE(code);
    CHECK(code->stage == shader::Stage::Vertex);
    CHECK(code->profile() == "vs_2_0");
    CHECK(code->instructions == 2); // mov and mul; dcl and def do not count
    CHECK(code->textureLoads == 0);
    REQUIRE(code->inputs.size() == 4);
    CHECK(code->inputs[0].usage == shader::InputUsage::Position);
    CHECK(code->inputs[1].usage == shader::InputUsage::Normal);
    CHECK(code->inputs[2].usage == shader::InputUsage::TexCoord);
    CHECK(code->inputs[2].usageIndex == 1);
    CHECK(code->inputs[2].registerIndex == 2);
    CHECK(code->inputs[3].usage == shader::InputUsage::BlendWeight);
    CHECK(code->declaresInput(shader::InputUsage::BlendWeight));
    CHECK_FALSE(code->declaresInput(shader::InputUsage::Tangent));
    CHECK(code->samplers.empty());

    REQUIRE(code->constantTable);
    const shader::ConstantTable& ctab = *code->constantTable;
    CHECK(ctab.target == "vs_2_0");
    CHECK(ctab.creator == "Synthetic compiler");
    CHECK(ctab.version == 0xFFFE0200u);
    CHECK(ctab.flags == 0x108);
    REQUIRE(ctab.constants.size() == 4);
    const shader::Constant* camera = ctab.find("CameraPos");
    REQUIRE(camera);
    CHECK(camera->registerSet == shader::RegisterSet::Float4);
    CHECK(camera->registerIndex == 13);
    CHECK(camera->registerName() == "c13");
    CHECK(camera->type.text() == "float3");
    const shader::Constant* matrix = ctab.find("VPM");
    REQUIRE(matrix);
    CHECK(matrix->registerCount == 4);
    CHECK(matrix->type.text() == "float4x4");
    const shader::Constant* lights = ctab.find("PL");
    REQUIRE(lights);
    CHECK(lights->type.parameterClass == shader::ParameterClass::Struct);
    CHECK(lights->type.elements == 5);
    REQUIRE(lights->type.members.size() == 2);
    CHECK(lights->type.members[1].name == "Pos");
    CHECK(lights->type.text() == "struct{float4 Color, float3 Pos}[5]");
    const shader::Constant* fade = ctab.find("Fade");
    REQUIRE(fade);
    REQUIRE(fade->defaultValue.size() == 4);
    CHECK(fade->defaultValue[0] == Approx(0.5f));
    CHECK(fade->defaultValue[3] == Approx(2.0f));
    CHECK(ctab.find("Nothing") == nullptr);
}

TEST_CASE("a synthetic pixel program yields its samplers", "[shader]")
{
    const Bytes table = TableBuilder().build(pixelConstants(), "ps_2_0", 0xFFFF0200u);
    const Result<shader::ByteCode> code = shader::parseByteCode(tokenStream(false, table));
    REQUIRE(code);
    CHECK(code->stage == shader::Stage::Pixel);
    CHECK(code->profile() == "ps_2_0");
    CHECK(code->instructions == 3);
    CHECK(code->textureLoads == 2);
    CHECK(code->inputs.empty());
    REQUIRE(code->samplers.size() == 2);
    CHECK(code->samplers[0].registerIndex == 0);
    CHECK(code->samplers[0].kind == shader::SamplerKind::Plane);
    CHECK(code->samplers[1].registerIndex == 1);
    CHECK(code->samplers[1].kind == shader::SamplerKind::Cube);
    REQUIRE(code->constantTable);
    const shader::Constant* diffuse = code->constantTable->find("DiffuseS");
    REQUIRE(diffuse);
    CHECK(diffuse->isSampler());
    CHECK(diffuse->registerName() == "s0");
    CHECK(diffuse->type.text() == "sampler2D");
    CHECK(code->constantTable->find("ReflectionMapS")->type.text() == "samplerCUBE");
    CHECK(code->constantTable->find("LocalSettings")->registerName() == "c11");
}

TEST_CASE("a token stream that is not a shader or ends early is refused", "[shader]")
{
    const Bytes table = TableBuilder().build(pixelConstants(), "ps_2_0", 0xFFFF0200u);
    CHECK_FALSE(shader::parseByteCode(Bytes{1, 2, 3}));
    CHECK_FALSE(shader::parseByteCode(Bytes{0, 0, 0, 0, 0xFF, 0xFF, 0, 0}));
    CHECK_FALSE(shader::parseByteCode(tokenStream(false, table, false)));
    Bytes truncated = tokenStream(true, table);
    truncated.resize(truncated.size() - 12);
    CHECK_FALSE(shader::parseByteCode(truncated));
    // a table whose string offsets point outside of it
    Bytes broken = table;
    broken[4] = 0xFF;
    broken[5] = 0xFF;
    CHECK_FALSE(shader::parseConstantTable(broken));
}

TEST_CASE("an include text is scanned for its structs, functions and defines", "[shader]")
{
    const std::string text = R"(struct TDirectionalLight
{
  float3              Dir;
  float4              Color;   // colour
};

// Shadow Info: used for receiving shadows
struct TShadowInfo
{
  float3      ShadowDir;
  float4x4    ShadowVPM;
};

#define     siFADE_START                       SettingsA.x
#define     siFADE_RANGE                       SettingsA.y

float4 DoDirectionalLight(const TDirectionalLight pDL,float3 pNormalWS)
{
  float4 Output     = max(0,dot(pNormalWS,pDL.Dir))*pDL.Color;
  return Output;
}

float3 GetDeformOffset(float4 pPos, float pTime)
{
  return pPos.xyz * pTime;
}
)";
    const std::vector<shader::Declaration> found = shader::parseIncludeText(text);
    std::map<std::string, const shader::Declaration*> byName;
    for (const shader::Declaration& declaration : found) {
        byName[declaration.name] = &declaration;
    }
    REQUIRE(found.size() == 6);
    REQUIRE(byName.count("TDirectionalLight") == 1);
    CHECK(byName["TDirectionalLight"]->kind == shader::Declaration::Kind::Struct);
    REQUIRE(byName["TDirectionalLight"]->members.size() == 2);
    CHECK(byName["TDirectionalLight"]->members[0].first == "float3");
    CHECK(byName["TDirectionalLight"]->members[0].second == "Dir");
    CHECK(byName["TDirectionalLight"]->members[1].second == "Color");
    REQUIRE(byName.count("TShadowInfo") == 1);
    CHECK(byName["TShadowInfo"]->members[1].first == "float4x4");
    REQUIRE(byName.count("siFADE_START") == 1);
    CHECK(byName["siFADE_START"]->kind == shader::Declaration::Kind::Define);
    CHECK(byName["siFADE_START"]->value == "SettingsA.x");
    REQUIRE(byName.count("DoDirectionalLight") == 1);
    CHECK(byName["DoDirectionalLight"]->kind == shader::Declaration::Kind::Function);
    CHECK(byName["DoDirectionalLight"]->type == "float4");
    REQUIRE(byName["DoDirectionalLight"]->members.size() == 2);
    CHECK(byName["DoDirectionalLight"]->members[0].first == "TDirectionalLight"); // const dropped
    CHECK(byName["DoDirectionalLight"]->members[0].second == "pDL");
    CHECK(byName["DoDirectionalLight"]->members[1].second == "pNormalWS");
    REQUIRE(byName.count("GetDeformOffset") == 1);
    CHECK(byName["GetDeformOffset"]->type == "float3");
    CHECK(byName["GetDeformOffset"]->members.size() == 2);
}

TEST_CASE("the console header is consistent only when the magic matches the stage and the parts add up", "[shader]")
{
    shader::ConsoleHeader header;
    header.magic = shader::ConsoleHeader::kVertexMagic;
    header.firstPart = 100;
    header.secondPart = 300;
    CHECK(header.consistent(shader::Stage::Vertex, 400));
    CHECK_FALSE(header.consistent(shader::Stage::Pixel, 400));
    CHECK_FALSE(header.consistent(shader::Stage::Vertex, 401));
    header.reserved = 1;
    CHECK_FALSE(header.consistent(shader::Stage::Vertex, 400));
}

TEST_CASE("every shader program of the system pack parses with a constant table and a console build", "[shader][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources/System.psp");
    REQUIRE(pack);
    const shader::ShaderLoader loader(*pack);
    const std::vector<const container::AssetRecord*> programs = loader.programs();
    const std::vector<const container::AssetRecord*> includes = loader.includes();
    CHECK(programs.size() == 145);
    CHECK(includes.size() == 4);

    size_t vertex = 0;
    size_t pixel = 0;
    size_t skinned = 0;
    size_t pointLights = 0;
    std::map<std::string, const shader::Program*> byKey;
    std::vector<shader::Program> loaded;
    loaded.reserve(programs.size());
    for (const container::AssetRecord* record : programs) {
        Result<shader::Program> program = loader.loadProgram(*record);
        REQUIRE(program);
        loaded.push_back(std::move(*program));
    }
    for (const shader::Program& program : loaded) {
        INFO(program.chunk << " " << program.name);
        (program.stage == shader::Stage::Vertex ? vertex : pixel) += 1;
        CHECK(program.code.major == 2);
        CHECK(program.code.minor == 0);
        CHECK(program.sourcePath == program.secondSourcePath);
        // "VS\Metal.fva" belongs to a vertex program, "PS\Metal.fpa" to a pixel one
        CHECK(program.sourcePath.rfind(program.stage == shader::Stage::Vertex ? "VS\\" : "PS\\", 0) == 0);
        REQUIRE(program.code.constantTable);
        CHECK(program.code.constantTable->target == program.code.profile());
        CHECK(program.code.constantTable->version ==
              (program.stage == shader::Stage::Vertex ? 0xFFFE0200u : 0xFFFF0200u));
        CHECK(program.code.constantTable->flags == 0x108);
        CHECK(program.code.instructions > 0);
        for (const shader::Constant& constant : program.code.constantTable->constants) {
            CHECK(constant.defaultValue.empty());
        }
        // the console build: a big-endian header naming the stage and two
        // parts that fill the blob
        CHECK(program.console.consistent(program.stage, program.consoleBuild.size()));
        // the byte code of the console build repeats the constant names
        const std::string console(program.consoleBuild.begin(), program.consoleBuild.end());
        for (const shader::Constant& constant : program.code.constantTable->constants) {
            if (constant.registerSet == shader::RegisterSet::Float4 || constant.isSampler()) {
                CHECK(console.find(constant.name) != std::string::npos);
            }
        }
        CHECK(console.find(program.stage == shader::Stage::Vertex ? "vs_3_0" : "ps_3_0") != std::string::npos);
        if (program.stage == shader::Stage::Vertex) {
            CHECK(program.code.declaresInput(shader::InputUsage::Position));
            CHECK(program.code.samplers.empty());
            // a W2 program skins: two weights, the palette of sixty bones
            const bool w2 = program.name.find("W2") != std::string::npos;
            CHECK(program.code.declaresInput(shader::InputUsage::BlendWeight) == w2);
            CHECK(program.code.declaresInput(shader::InputUsage::BlendIndices) == w2);
            const shader::Constant* bones = program.code.constantTable->find("BoneMatrices");
            CHECK((bones != nullptr) == w2);
            if (bones) {
                CHECK(bones->type.text() == "float3x4[60]");
                CHECK(bones->registerIndex == 40);
                ++skinned;
            }
            // a PL4 program lights with the array of point lights
            if (program.name.find("PL4") != std::string::npos) {
                const shader::Constant* lights = program.code.constantTable->find("PL");
                REQUIRE(lights);
                CHECK(lights->type.parameterClass == shader::ParameterClass::Struct);
                CHECK((lights->type.elements == 5 || lights->type.elements == 4));
                ++pointLights;
            }
        } else {
            CHECK(program.code.inputs.empty());
            // every sampler the table names is declared with its kind
            for (const shader::Constant& constant : program.code.constantTable->constants) {
                if (!constant.isSampler()) {
                    continue;
                }
                bool declared = false;
                for (const shader::SamplerDeclaration& sampler : program.code.samplers) {
                    if (sampler.registerIndex == constant.registerIndex) {
                        declared = true;
                        const bool cube = constant.type.type == shader::ParameterType::SamplerCube;
                        CHECK(sampler.kind == (cube ? shader::SamplerKind::Cube : shader::SamplerKind::Plane));
                    }
                }
                CHECK(declared);
            }
        }
        byKey[std::string(shader::stageName(program.stage)) + " " + program.name] = &program;
    }
    CHECK(vertex == 77);
    CHECK(pixel == 68);
    CHECK(skinned == 16);
    CHECK(pointLights == 15);

    // the families the material classes draw with: what they sample and what
    // they are fed
    const auto sampler = [](const shader::Program& program, const char* name) {
        const shader::Constant* constant = program.code.constantTable->find(name);
        return constant != nullptr && constant->isSampler() ? static_cast<int>(constant->registerIndex) : -1;
    };
    REQUIRE(byKey.count("pixel Metal") == 1);
    const shader::Program& metal = *byKey["pixel Metal"];
    CHECK(sampler(metal, "DiffuseS") == 0);
    CHECK(sampler(metal, "NormalMapS") == 1);
    CHECK(sampler(metal, "MaskS") == 2);
    CHECK(sampler(metal, "ReflectionMapS") == 3);
    CHECK(sampler(metal, "SpecularMapS") == 4);
    CHECK(metal.code.constantTable->find("ReflectionMapS")->type.type == shader::ParameterType::SamplerCube);
    CHECK(metal.code.constantTable->find("LocalSettings")->registerName() == "c11");
    CHECK(metal.code.textureLoads == 5);

    REQUIRE(byKey.count("pixel Relief") == 1);
    const shader::Program& relief = *byKey["pixel Relief"];
    CHECK(sampler(relief, "DiffuseS") == 0);
    CHECK(sampler(relief, "NormalMapS") == 1);
    CHECK(sampler(relief, "MaskS") == 2);
    CHECK(sampler(relief, "SpecularMapS") == 4);
    CHECK(sampler(relief, "ReflectionMapS") == -1);
    CHECK(relief.code.constantTable->find("C10")->type.text() == "float3");

    REQUIRE(byKey.count("pixel ReflectivePPL") == 1);
    const shader::Program& reflective = *byKey["pixel ReflectivePPL"];
    CHECK(sampler(reflective, "ReflectionMapS") == 2);
    CHECK(sampler(reflective, "ReflectionMaskS") == 3);
    CHECK(reflective.code.constantTable->find("FresnelMinMax")->type.text() == "float2");

    REQUIRE(byKey.count("pixel DefaultPPL") == 1);
    CHECK(sampler(*byKey["pixel DefaultPPL"], "NormalMapS") == 1);
    REQUIRE(byKey.count("pixel DefaultVL") == 1);
    CHECK(byKey["pixel DefaultVL"]->code.samplers.size() == 1);
    REQUIRE(byKey.count("pixel Fill") == 1);
    CHECK(byKey["pixel Fill"]->code.constantTable->find("FillColor")->type.text() == "float4");
    CHECK(byKey["pixel Fill"]->code.textureLoads == 0);
    REQUIRE(byKey.count("vertex Tree") == 1);
    CHECK(byKey["vertex Tree"]->code.constantTable->find("ShadeParamA") != nullptr);
    CHECK(byKey["vertex Tree"]->code.constantTable->find("ShadeParamB") != nullptr);
    REQUIRE(byKey.count("vertex WindVL") == 1);
    CHECK(byKey["vertex WindVL"]->code.constantTable->find("DeformSettings1") != nullptr);
    REQUIRE(byKey.count("pixel Overlord") == 1);
    CHECK(byKey["pixel Overlord"]->code.constantTable->find("SpecularColor")->type.text() == "float3");
    REQUIRE(byKey.count("vertex Waterfall") == 1);
    CHECK(byKey["vertex Waterfall"]->code.constantTable->find("ScrollSettings") != nullptr);
    REQUIRE(byKey.count("pixel Lava") == 1);
    CHECK(byKey["pixel Lava"]->code.constantTable->find("DistortionSettings") != nullptr);

    // every material program family reads the vertex the meshes store
    for (const char* name : {"vertex Metal", "vertex Relief", "vertex DefaultPPL", "vertex ReflectivePPL"}) {
        REQUIRE(byKey.count(name) == 1);
        CHECK(byKey[name]->code.declaresInput(shader::InputUsage::Tangent));
        CHECK(byKey[name]->code.declaresInput(shader::InputUsage::Normal));
        CHECK(byKey[name]->code.declaresInput(shader::InputUsage::TexCoord));
        CHECK(byKey[name]->code.declaresInput(shader::InputUsage::Color));
    }
    CHECK_FALSE(byKey["vertex DefaultVL"]->code.declaresInput(shader::InputUsage::Tangent));

    // The family class 32 draws with carries no light at all: neither the
    // ambient nor the array of directional lights every lit family is fed,
    // and no normal on the way in. Fill is fed one colour and samples nothing.
    // That is what the unlit flag of the class table stands on.
    for (const char* name : {"vertex Default", "pixel Default", "pixel Fill"}) {
        REQUIRE(byKey.count(name) == 1);
        INFO(name);
        CHECK(byKey[name]->code.constantTable->find("DL") == nullptr);
        CHECK(byKey[name]->code.constantTable->find("Ambient") == nullptr);
        CHECK(byKey[name]->code.constantTable->find("PL") == nullptr);
    }
    CHECK_FALSE(byKey["vertex Default"]->code.declaresInput(shader::InputUsage::Normal));
    CHECK(byKey["vertex Default"]->code.declaresInput(shader::InputUsage::TexCoord));
    // where a family lights follows from its model: the vertex lit one is fed
    // the lights in the vertex program, the per pixel ones in the pixel program
    for (const char* name : {"vertex DefaultVL", "pixel DefaultPPL", "pixel Metal", "pixel Relief"}) {
        REQUIRE(byKey.count(name) == 1);
        INFO(name);
        CHECK(byKey[name]->code.constantTable->find("DL") != nullptr);
        CHECK(byKey[name]->code.constantTable->find("Ambient") != nullptr);
    }
    CHECK(byKey["vertex Metal"]->code.constantTable->find("PL") != nullptr);

    // the four include texts and what they declare
    std::map<std::string, std::vector<shader::Declaration>> texts;
    for (const container::AssetRecord* record : includes) {
        Result<shader::Include> include = loader.loadInclude(*record);
        REQUIRE(include);
        texts[include->name] = shader::parseIncludeText(include->text);
    }
    REQUIRE(texts.size() == 4);
    const auto names = [&](const std::string& include, shader::Declaration::Kind kind) {
        std::set<std::string> out;
        for (const shader::Declaration& declaration : texts.at(include)) {
            if (declaration.kind == kind) {
                out.insert(declaration.name);
            }
        }
        return out;
    };
    CHECK(names("VSTypes", shader::Declaration::Kind::Struct) ==
          std::set<std::string>{"TDirectionalLight", "TPointLight", "TShadowInfo"});
    CHECK(names("VSTypes", shader::Declaration::Kind::Define).size() == 6);
    CHECK(names("PSTypes", shader::Declaration::Kind::Struct) == std::set<std::string>{"TDirectionalLight"});
    CHECK(names("VSProc", shader::Declaration::Kind::Function) ==
          std::set<std::string>{"DoDirectionalLight", "DoPointLight", "CalcAttenuation", "DoPointLightPP",
                                "GenerateShadowBlendValue", "GenerateShadowBias", "TransformToTangentSpace",
                                "GetDeformOffset"});
    CHECK(names("PSProc", shader::Declaration::Kind::Function) ==
          std::set<std::string>{"DoDirectionalLight", "DoPointLight", "DoPointLightFast", "ColumnMatrixTransform"});

    // a name finds the vertex and the pixel program that share it
    const std::vector<const container::AssetRecord*> both = loader.find("metal");
    CHECK(both.size() == 2);
    CHECK(loader.find("[SHADERS]PS\\0").size() == 1);
    CHECK(loader.find("nothing of the kind").empty());
}
