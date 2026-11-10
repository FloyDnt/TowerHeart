#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/shader/shader.hpp>

#include <cstdio>
#include <filesystem>
#include <utility>

namespace th::cli {

namespace {

std::string hexWord(u32 value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%08x", value);
    return buffer;
}

/// The pack `thcli shader` reads: a pack file as given, or the system pack
/// under a game root, which is the one pack of the installation that holds
/// shader records.
std::filesystem::path shaderPackPath(const std::filesystem::path& given)
{
    std::error_code ec;
    if (std::filesystem::is_directory(given, ec)) {
        return given / "Resources" / "System.psp";
    }
    return given;
}

json::Value constantTypeJson(const shader::ConstantType& type)
{
    json::Value out = json::Value::object();
    out.set("class", shader::parameterClassName(type.parameterClass));
    out.set("type", shader::parameterTypeName(type.type));
    out.set("rows", static_cast<int>(type.rows));
    out.set("columns", static_cast<int>(type.columns));
    out.set("elements", static_cast<int>(type.elements));
    out.set("text", type.text());
    if (!type.members.empty()) {
        json::Value members = json::Value::array();
        for (const shader::StructMember& member : type.members) {
            json::Value entry = json::Value::object();
            entry.set("name", member.name);
            entry.set("type", constantTypeJson(member.type));
            members.push(std::move(entry));
        }
        out.set("members", std::move(members));
    }
    return out;
}

/// The JSON of the constant table of a program: its target, creator and flags, and every constant.
json::Value constantTableJson(const shader::ConstantTable& table)
{
    json::Value ctab = json::Value::object();
    ctab.set("target", table.target);
    ctab.set("creator", table.creator);
    ctab.set("flags", table.flags);
    json::Value constants = json::Value::array();
    for (const shader::Constant& constant : table.constants) {
        json::Value entry = json::Value::object();
        entry.set("name", constant.name);
        entry.set("registerSet", shader::registerSetName(constant.registerSet));
        entry.set("register", constant.registerName());
        entry.set("registerCount", static_cast<int>(constant.registerCount));
        entry.set("type", constantTypeJson(constant.type));
        if (!constant.defaultValue.empty()) {
            json::Value defaults = json::Value::array();
            for (const f32 value : constant.defaultValue) {
                defaults.push(static_cast<double>(value));
            }
            entry.set("defaultValue", std::move(defaults));
        }
        constants.push(std::move(entry));
    }
    ctab.set("constants", std::move(constants));
    return ctab;
}

json::Value programJson(const shader::Program& program)
{
    json::Value out = json::Value::object();
    out.set("chunk", program.chunk);
    out.set("name", program.name);
    out.set("stage", shader::stageName(program.stage));
    out.set("profile", program.code.profile());
    out.set("sourcePath", program.sourcePath);
    out.set("secondSourcePath", program.secondSourcePath);
    out.set("byteCodeBytes", static_cast<unsigned long long>(program.byteCode.size()));
    out.set("instructionCount", program.code.instructions);
    out.set("textureLoads", program.code.textureLoads);
    json::Value inputs = json::Value::array();
    for (const shader::InputDeclaration& input : program.code.inputs) {
        json::Value entry = json::Value::object();
        entry.set("register", "v" + std::to_string(input.registerIndex));
        entry.set("usage", shader::inputUsageName(input.usage));
        entry.set("usageIndex", static_cast<int>(input.usageIndex));
        inputs.push(std::move(entry));
    }
    out.set("inputs", std::move(inputs));
    json::Value samplers = json::Value::array();
    for (const shader::SamplerDeclaration& sampler : program.code.samplers) {
        json::Value entry = json::Value::object();
        entry.set("register", "s" + std::to_string(sampler.registerIndex));
        entry.set("kind", shader::samplerKindName(sampler.kind));
        samplers.push(std::move(entry));
    }
    out.set("samplers", std::move(samplers));
    if (program.code.constantTable) {
        out.set("constantTable", constantTableJson(*program.code.constantTable));
    }
    json::Value console = json::Value::object();
    console.set("bytes", static_cast<unsigned long long>(program.consoleBuild.size()));
    console.set("magic", hexWord(program.console.magic));
    console.set("firstPart", program.console.firstPart);
    console.set("secondPart", program.console.secondPart);
    console.set("consistent", program.console.consistent(program.stage, program.consoleBuild.size()));
    out.set("consoleBuild", std::move(console));
    return out;
}

/// One operand of a disassembled instruction: the text it is written as and
/// the register it names.
json::Value operandJson(const shader::Operand& operand)
{
    json::Value out = json::Value::object();
    out.set("text", operand.text());
    out.set("file", shader::registerTypeName(operand.type));
    out.set("index", static_cast<int>(operand.index));
    if (operand.destination) {
        std::string mask;
        for (int i = 0; i < 4; ++i) {
            if ((operand.writeMask & (1u << i)) != 0) {
                mask += "xyzw"[i];
            }
        }
        out.set("writeMask", mask);
    } else {
        std::string swizzle;
        for (const u8 component : operand.swizzle) {
            swizzle += "xyzw"[component & 3u];
        }
        out.set("swizzle", swizzle);
        if (operand.modifier != shader::SourceModifier::None) {
            out.set("modifier", shader::sourceModifierName(operand.modifier));
        }
    }
    if (operand.relative) {
        out.set("relative", true);
    }
    return out;
}

json::Value instructionJson(const shader::Instruction& instruction)
{
    json::Value out = json::Value::object();
    out.set("name", instruction.name);
    out.set("opcode", shader::opcodeName(instruction.opcode));
    out.set("text", instruction.text());
    json::Value operands = json::Value::array();
    for (const shader::Operand& operand : instruction.operands) {
        operands.push(operandJson(operand));
    }
    out.set("operands", std::move(operands));
    if (!instruction.constants.empty()) {
        json::Value values = json::Value::array();
        for (const f32 value : instruction.constants) {
            values.push(static_cast<double>(value));
        }
        out.set("constants", std::move(values));
    }
    if (instruction.input) {
        out.set("usage", shader::inputUsageName(instruction.input->usage));
        out.set("usageIndex", static_cast<int>(instruction.input->usageIndex));
    }
    if (instruction.sampler) {
        out.set("sampler", shader::samplerKindName(*instruction.sampler));
    }
    return out;
}

json::Value includeJson(const shader::Include& include)
{
    json::Value out = json::Value::object();
    out.set("chunk", include.chunk);
    out.set("name", include.name);
    out.set("text", include.text);
    json::Value declarations = json::Value::array();
    for (const shader::Declaration& declaration : shader::parseIncludeText(include.text)) {
        json::Value entry = json::Value::object();
        entry.set("kind", shader::declarationKindName(declaration.kind));
        entry.set("name", declaration.name);
        if (!declaration.type.empty()) {
            entry.set("type", declaration.type);
        }
        if (!declaration.value.empty()) {
            entry.set("value", declaration.value);
        }
        if (!declaration.members.empty()) {
            json::Value members = json::Value::array();
            for (const auto& [type, name] : declaration.members) {
                json::Value member = json::Value::object();
                member.set("type", type);
                member.set("name", name);
                members.push(std::move(member));
            }
            entry.set("members", std::move(members));
        }
        declarations.push(std::move(entry));
    }
    out.set("declarations", std::move(declarations));
    return out;
}

/// The listing of a program, or the reason there is none.
void printDisassembly(const shader::Program& program)
{
    const Result<shader::Disassembly> listing = shader::disassemble(ByteSpan(program.byteCode));
    if (!listing) {
        line("disassembly: {}", listing.error().message);
        return;
    }
    line("");
    for (const shader::Instruction& instruction : listing->instructions) {
        line("  {}", instruction.text());
    }
}

void printProgram(const shader::Program& program)
{
    line("shader     : {}  {}  ({} program, {})", program.chunk, program.name, shader::stageName(program.stage),
         program.code.profile());
    line("source     : {}{}", program.sourcePath,
         program.secondSourcePath == program.sourcePath ? "" : "  (field 67: " + program.secondSourcePath + ")");
    line("byte code  : {} bytes, {} instructions, {} texture loads", program.byteCode.size(), program.code.instructions,
         program.code.textureLoads);
    line("console    : {} bytes, magic {}, parts {} + {}{}", program.consoleBuild.size(),
         hexWord(program.console.magic), program.console.firstPart, program.console.secondPart,
         program.console.consistent(program.stage, program.consoleBuild.size()) ? "" : "  (header does not add up)");
    if (!program.code.inputs.empty()) {
        std::string inputs;
        for (const shader::InputDeclaration& input : program.code.inputs) {
            if (!inputs.empty()) {
                inputs += ", ";
            }
            inputs += "v" + std::to_string(input.registerIndex) + " " + shader::inputUsageName(input.usage);
            if (input.usageIndex != 0) {
                inputs += std::to_string(input.usageIndex);
            }
        }
        line("inputs     : {}", inputs);
    }
    if (!program.code.samplers.empty()) {
        std::string samplers;
        for (const shader::SamplerDeclaration& sampler : program.code.samplers) {
            if (!samplers.empty()) {
                samplers += ", ";
            }
            samplers += "s" + std::to_string(sampler.registerIndex) + " " + shader::samplerKindName(sampler.kind);
        }
        line("samplers   : {}", samplers);
    }
    if (!program.code.constantTable) {
        line("constants  : no constant table");
        return;
    }
    const shader::ConstantTable& table = *program.code.constantTable;
    line("constants  : {} ({}, flags {}, {})", table.constants.size(), table.target, hexWord(table.flags),
         table.creator);
    for (const shader::Constant& constant : table.constants) {
        std::string defaults;
        if (!constant.defaultValue.empty()) {
            defaults = "  default";
            for (const f32 value : constant.defaultValue) {
                defaults += " " + str::format("{}", value);
            }
        }
        line("  {} {} {} x{} {}{}", padRight(constant.name, 28),
             padRight(shader::registerSetName(constant.registerSet), 8), padRight(constant.registerName(), 5),
             padRight(std::to_string(constant.registerCount), 3), constant.type.text(), defaults);
    }
}

void printInclude(const shader::Include& include, bool withText)
{
    line("include    : {}  {}  ({} characters)", include.chunk, include.name, include.text.size());
    for (const shader::Declaration& declaration : shader::parseIncludeText(include.text)) {
        std::string members;
        for (const auto& [type, name] : declaration.members) {
            if (!members.empty()) {
                members += ", ";
            }
            members += type.empty() ? name : type + " " + name;
        }
        switch (declaration.kind) {
        case shader::Declaration::Kind::Struct: line("  struct   {} { {} }", declaration.name, members); break;
        case shader::Declaration::Kind::Function:
            line("  function {} {}({})", declaration.type, declaration.name, members);
            break;
        case shader::Declaration::Kind::Define: line("  define   {} = {}", declaration.name, declaration.value); break;
        }
    }
    if (withText) {
        line("");
        print(include.text);
        if (include.text.empty() || include.text.back() != '\n') {
            line("");
        }
    }
}

/// What the parts of `thcli shader` share: where the pack lies and the options.
struct ShaderCommand
{
    std::filesystem::path path;
    std::string wanted;
    bool asJson = false;
    bool withListing = false;
    bool withSource = false;
};

/// Prints the line of one program in the list of every record.
void printProgramSummary(const shader::Program& program)
{
    line("{} {} {} {} bytes  {} instructions  {} constants  {} samplers  {}", padRight(program.chunk, 26),
         padRight(program.name, 24), padRight(program.code.profile(), 6),
         padLeft(std::to_string(program.byteCode.size()), 5), padLeft(std::to_string(program.code.instructions), 3),
         padLeft(std::to_string(program.code.constantTable ? program.code.constantTable->constants.size() : 0), 2),
         padLeft(std::to_string(program.code.samplers.size()), 2), program.sourcePath);
}

/// Prints every program and include text of the pack, one line or one JSON entry each; the exit code.
int listShaders(const ShaderCommand& command, const shader::ShaderLoader& loader)
{
    // the whole list: one line per record
    json::Value programs = json::Value::array();
    json::Value includes = json::Value::array();
    size_t vertex = 0;
    size_t pixel = 0;
    for (const container::AssetRecord* record : loader.programs()) {
        Result<shader::Program> program = loader.loadProgram(*record);
        if (!program) {
            return fail(program.error().message);
        }
        (program->stage == shader::Stage::Vertex ? vertex : pixel) += 1;
        if (command.asJson) {
            programs.push(programJson(*program));
            continue;
        }
        printProgramSummary(*program);
    }
    for (const container::AssetRecord* record : loader.includes()) {
        Result<shader::Include> include = loader.loadInclude(*record);
        if (!include) {
            return fail(include.error().message);
        }
        if (command.asJson) {
            includes.push(includeJson(*include));
            continue;
        }
        line("{} {} include {} characters  {} declarations", padRight(include->chunk, 26), padRight(include->name, 24),
             padLeft(std::to_string(include->text.size()), 5), shader::parseIncludeText(include->text).size());
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("programs", std::move(programs));
        out.set("includes", std::move(includes));
        printJson(out);
    } else {
        line("");
        line("{} vertex programs, {} pixel programs, {} include texts in {}", vertex, pixel, loader.includes().size(),
             file::toUtf8(command.path));
    }
    return 0;
}

/// What the records named gather: their JSON entries, and whether the next one printed is the first.
struct ShaderReport
{
    json::Value all = json::Value::array();
    bool first = true;
};

/// Prints the empty line that parts two records and the file line of the next one.
void printShaderHead(const ShaderCommand& command, ShaderReport& report)
{
    if (!report.first) {
        line("");
    }
    report.first = false;
    line("file       : {}", file::toUtf8(command.path));
}

/// Prints an include text the second argument names, or adds its JSON entry; the exit code.
int showInclude(const ShaderCommand& command, const shader::ShaderLoader& loader, const container::AssetRecord& record,
                ShaderReport& report)
{
    Result<shader::Include> include = loader.loadInclude(record);
    if (!include) {
        return fail(include.error().message);
    }
    if (command.asJson) {
        report.all.push(includeJson(*include));
        return 0;
    }
    printShaderHead(command, report);
    printInclude(*include, command.withSource);
    return 0;
}

/// Adds the disassembled instructions of the program to its JSON entry; the exit code.
int addInstructionsJson(json::Value& entry, const shader::Program& program)
{
    const Result<shader::Disassembly> listing = shader::disassemble(ByteSpan(program.byteCode));
    if (!listing) {
        return fail(listing.error().message);
    }
    json::Value instructions = json::Value::array();
    for (const shader::Instruction& instruction : listing->instructions) {
        instructions.push(instructionJson(instruction));
    }
    entry.set("instructions", std::move(instructions));
    return 0;
}

/// Prints a program the second argument names, or adds its JSON entry; the exit code.
int showProgram(const ShaderCommand& command, const shader::ShaderLoader& loader, const container::AssetRecord& record,
                ShaderReport& report)
{
    Result<shader::Program> program = loader.loadProgram(record);
    if (!program) {
        return fail(program.error().message);
    }
    if (command.asJson) {
        json::Value entry = programJson(*program);
        if (command.withListing) {
            if (const int code = addInstructionsJson(entry, *program); code != 0) {
                return code;
            }
        }
        report.all.push(std::move(entry));
        return 0;
    }
    printShaderHead(command, report);
    printProgram(*program);
    if (command.withListing) {
        printDisassembly(*program);
    }
    return 0;
}

/// Prints the programs and include texts the second argument names; the exit code.
int showShaders(const ShaderCommand& command, const shader::ShaderLoader& loader)
{
    const std::vector<const container::AssetRecord*> found = loader.find(command.wanted);
    if (found.empty()) {
        return fail("no shader record is named " + command.wanted);
    }
    ShaderReport report;
    for (const container::AssetRecord* record : found) {
        const int code = shader::recordClass::isInclude(record->record.flag)
                             ? showInclude(command, loader, *record, report)
                             : showProgram(command, loader, *record, report);
        if (code != 0) {
            return code;
        }
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("shaders", std::move(report.all));
        printJson(out);
    }
    return 0;
}

constexpr Argument kShaderArguments[] = {
    {.name = "game root|System.psp",
     .kind = Kind::FileOrRoot,
     .meaning = "the system pack, or a game root standing for its Resources/System.psp"},
    {.name = "name|chunk", .required = false, .meaning = "a program or an include text by its name or chunk"},
};
constexpr Option kShaderOptions[] = {
    {.name = "source", .meaning = "print an include text"},
    {.name = "disasm", .meaning = "print the byte code instruction by instruction"},
    kJsonOption,
};
constexpr Form kShaderForms[] = {
    {.id = "shader",
     .usage = "thcli shader <game root|System.psp> [<name|chunk>] [--source] [--disasm] [--json]",
     .description = "the vertex and pixel programs of the system pack and their include texts: one line each, or "
                    "for one name the profile, the inputs, the samplers, the constant table and the console build; "
                    "--source prints an include text, --disasm the byte code instruction by instruction",
     .arguments = kShaderArguments,
     .options = kShaderOptions},
};

} // namespace

const Description kShaderDescription{.summary = "the vertex and pixel programs of the system pack",
                                     .forms = kShaderForms};

int runShader(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli shader <game root|System.psp> [<name|chunk>] [--source] [--disasm] [--json]");
    }
    const std::filesystem::path path = shaderPackPath(file::fromUtf8(args.positional[0]));
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    const shader::ShaderLoader loader(*opened);
    ShaderCommand command;
    command.path = path;
    command.wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    command.asJson = args.has("json");
    command.withListing = args.has("disasm");
    command.withSource = args.has("source");

    if (command.wanted.empty()) {
        return listShaders(command, loader);
    }
    return showShaders(command, loader);
}

} // namespace th::cli
