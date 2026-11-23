#include <th/core/strings.hpp>
#include <th/script/lua50.hpp>

#include <array>
#include <cstdio>
#include <string>

namespace th::script {

namespace {

struct OpInfo
{
    const char* name;
    OpMode mode;
    bool rkB; // the virtual machine reads B as RK
    bool rkC;
};

// The opcode table of Lua 5.0, in order. OP_FORPREP and the numeric-for
// rewrite belong to 5.1; here a numeric for is a jump into OP_FORLOOP.
constexpr std::array<OpInfo, kOpCodeCount> kOps = {{
    {"MOVE", OpMode::ABC, false, false},      {"LOADK", OpMode::ABx, false, false},
    {"LOADBOOL", OpMode::ABC, false, false},  {"LOADNIL", OpMode::ABC, false, false},
    {"GETUPVAL", OpMode::ABC, false, false},  {"GETGLOBAL", OpMode::ABx, false, false},
    {"GETTABLE", OpMode::ABC, false, true},   {"SETGLOBAL", OpMode::ABx, false, false},
    {"SETUPVAL", OpMode::ABC, false, false},  {"SETTABLE", OpMode::ABC, true, true},
    {"NEWTABLE", OpMode::ABC, false, false},  {"SELF", OpMode::ABC, false, true},
    {"ADD", OpMode::ABC, true, true},         {"SUB", OpMode::ABC, true, true},
    {"MUL", OpMode::ABC, true, true},         {"DIV", OpMode::ABC, true, true},
    {"POW", OpMode::ABC, true, true},         {"UNM", OpMode::ABC, false, false},
    {"NOT", OpMode::ABC, false, false},       {"CONCAT", OpMode::ABC, false, false},
    {"JMP", OpMode::AsBx, false, false},      {"EQ", OpMode::ABC, true, true},
    {"LT", OpMode::ABC, true, true},          {"LE", OpMode::ABC, true, true},
    {"TEST", OpMode::ABC, false, false},      {"CALL", OpMode::ABC, false, false},
    {"TAILCALL", OpMode::ABC, false, false},  {"RETURN", OpMode::ABC, false, false},
    {"FORLOOP", OpMode::AsBx, false, false},  {"TFORLOOP", OpMode::ABC, false, false},
    {"TFORPREP", OpMode::AsBx, false, false}, {"SETLIST", OpMode::ABx, false, false},
    {"SETLISTO", OpMode::ABx, false, false},  {"CLOSE", OpMode::ABC, false, false},
    {"CLOSURE", OpMode::ABx, false, false},
}};

// Columns of a code line: pc, [line], opcode, operands, then the comment.
constexpr size_t kPcWidth = 5;
constexpr size_t kLineWidth = 7;
constexpr size_t kNameWidth = 10;
constexpr size_t kOperandWidth = 12;

std::string padRight(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

std::string padLeft(const std::string& text, size_t width)
{
    return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

void appendTrimmed(std::string& out, std::string line)
{
    while (!line.empty() && line.back() == ' ') {
        line.pop_back();
    }
    out += line;
    out += '\n';
}

/// The number format of Lua itself: %.14g.
std::string numberText(f64 value)
{
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer), "%.14g", value);
    return buffer;
}

std::string quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7F) {
                char escape[8];
                std::snprintf(escape, sizeof(escape), "\\%d", static_cast<unsigned char>(c));
                out += escape;
            } else {
                out += c;
            }
            break;
        }
    }
    out += '"';
    return out;
}

std::string constantText(const LuaFunction& function, u64 index)
{
    if (index >= function.constants.size()) {
        return "? (" + std::to_string(index) + " of " + std::to_string(function.constants.size()) + ")";
    }
    const LuaConstant& constant = function.constants[static_cast<size_t>(index)];
    switch (constant.type) {
    case LuaType::Nil: return "nil";
    case LuaType::Boolean: return constant.boolean ? "true" : "false";
    case LuaType::Number: return numberText(constant.number);
    case LuaType::String: return quoted(constant.string);
    }
    return "?";
}

/// Bare text of a string constant, for the name a global is read under.
std::string globalName(const LuaFunction& function, u64 index)
{
    if (index < function.constants.size() && function.constants[static_cast<size_t>(index)].type == LuaType::String) {
        return function.constants[static_cast<size_t>(index)].string;
    }
    return constantText(function, index);
}

std::string upvalueName(const LuaFunction& function, u64 index)
{
    return index < function.upvalues.size() ? function.upvalues[static_cast<size_t>(index)] : "?";
}

/// An RK operand: a register stays a register, the rest is the constant.
std::string rkText(const LuaFunction& function, u16 value)
{
    return value < kMaxStack ? "R" + std::to_string(value) : constantText(function, value - kMaxStack);
}

bool isConstant(u16 value)
{
    return value >= kMaxStack;
}

std::string operandText(const Instruction& in, OpMode mode)
{
    switch (mode) {
    case OpMode::ABC: return std::to_string(in.a) + " " + std::to_string(in.b) + " " + std::to_string(in.c);
    case OpMode::ABx: return std::to_string(in.a) + " " + std::to_string(in.bx);
    case OpMode::AsBx: return std::to_string(in.a) + " " + std::to_string(in.sbx);
    }
    return {};
}

/// Everything behind the "; " of a code line; empty when there is nothing to say.
std::string commentFor(const LuaFunction& function, const Instruction& in, u64 pc)
{
    if (!in.known()) {
        char raw[32];
        std::snprintf(raw, sizeof(raw), "0x%08x", static_cast<unsigned>(function.code[static_cast<size_t>(pc)]));
        return "opcode " + std::to_string(in.opcode) + ", word " + raw;
    }
    const OpInfo& info = kOps[in.opcode];
    switch (in.op()) {
    case OpCode::LoadK: return constantText(function, in.bx);
    case OpCode::GetGlobal:
    case OpCode::SetGlobal: return globalName(function, in.bx);
    case OpCode::GetUpval:
    case OpCode::SetUpval: return upvalueName(function, in.b);
    case OpCode::Closure: return "function " + std::to_string(in.bx);
    case OpCode::Jmp:
    case OpCode::ForLoop:
    case OpCode::TForPrep: return "to " + std::to_string(static_cast<i64>(pc) + 1 + in.sbx);
    default: break;
    }
    // The rest is worth a comment only when an RK operand is a constant.
    const bool constantB = info.rkB && isConstant(in.b);
    const bool constantC = info.rkC && isConstant(in.c);
    if (!constantB && !constantC) {
        return {};
    }
    if (info.rkB && info.rkC) {
        return rkText(function, in.b) + " " + rkText(function, in.c);
    }
    return rkText(function, info.rkB ? in.b : in.c);
}

void writeFunction(const LuaFunction& function, std::string& out)
{
    std::string source = function.source;
    if (!source.empty() && (source.front() == '@' || source.front() == '=')) {
        source.erase(0, 1);
    }
    if (source.empty()) {
        source = "?"; // the scripts of the game store no chunk name
    }
    appendTrimmed(out,
                  str::format("{} <{}:{}> ({} instructions, {} bytes)", function.lineDefined == 0 ? "main" : "function",
                              source, function.lineDefined, function.code.size(), function.code.size() * 4));
    appendTrimmed(out, str::format("{}{} params, {} stacks, {} upvalues, {} locals, {} constants, {} functions",
                                   static_cast<u32>(function.numParams), function.isVararg ? "+" : "",
                                   static_cast<u32>(function.maxStack), static_cast<u32>(function.numUpvalues),
                                   function.locals.size(), function.constants.size(), function.children.size()));

    for (u64 pc = 0; pc < function.code.size(); ++pc) {
        const Instruction in = decodeInstruction(function.code[static_cast<size_t>(pc)]);
        const OpMode mode = opCodeMode(in.opcode);
        const i32 line = pc < function.lineInfo.size() ? function.lineInfo[static_cast<size_t>(pc)] : 0;
        std::string text = padLeft(std::to_string(pc), kPcWidth) + "  ";
        text += padRight("[" + std::to_string(line) + "]", kLineWidth);
        text += padRight(std::string(opCodeName(in.opcode)), kNameWidth);
        text += padRight(operandText(in, mode), kOperandWidth);
        const std::string comment = commentFor(function, in, pc);
        if (!comment.empty()) {
            text += "; " + comment;
        }
        appendTrimmed(out, std::move(text));
    }

    appendTrimmed(out, str::format("constants ({}):", function.constants.size()));
    for (u64 i = 0; i < function.constants.size(); ++i) {
        appendTrimmed(out, padLeft(std::to_string(i), kPcWidth) + "  " + constantText(function, i));
    }
    if (!function.locals.empty()) {
        appendTrimmed(out, str::format("locals ({}):", function.locals.size()));
        for (u64 i = 0; i < function.locals.size(); ++i) {
            const LuaLocal& local = function.locals[static_cast<size_t>(i)];
            appendTrimmed(out, str::format("{}  {}  pc {}..{}", padLeft(std::to_string(i), kPcWidth), local.name,
                                           local.startPc, local.endPc));
        }
    }
    if (!function.upvalues.empty()) {
        appendTrimmed(out, str::format("upvalues ({}):", function.upvalues.size()));
        for (u64 i = 0; i < function.upvalues.size(); ++i) {
            appendTrimmed(out, padLeft(std::to_string(i), kPcWidth) + "  " + function.upvalues[static_cast<size_t>(i)]);
        }
    }
    for (const LuaFunction& child : function.children) {
        out += '\n';
        writeFunction(child, out);
    }
}

} // namespace

Instruction decodeInstruction(u32 word)
{
    Instruction in;
    in.opcode = static_cast<u8>(word & 0x3F);
    in.c = static_cast<u16>((word >> 6) & 0x1FF);
    in.b = static_cast<u16>((word >> 15) & 0x1FF);
    in.a = static_cast<u8>((word >> 24) & 0xFF);
    in.bx = (word >> 6) & 0x3FFFF;
    in.sbx = static_cast<i32>(in.bx) - kMaxArgSBx;
    return in;
}

u32 closureUpvalues(const LuaFunction& function, const Instruction& in)
{
    if (!in.known() || in.op() != OpCode::Closure || in.bx >= function.children.size()) {
        return 0;
    }
    return function.children[in.bx].numUpvalues;
}

std::string_view opCodeName(u8 opcode)
{
    return opcode < kOpCodeCount ? std::string_view(kOps[opcode].name) : std::string_view("UNKNOWN");
}

OpMode opCodeMode(u8 opcode)
{
    return opcode < kOpCodeCount ? kOps[opcode].mode : OpMode::ABC;
}

std::string disassemble(const LuaFunction& function)
{
    std::string out;
    writeFunction(function, out);
    return out;
}

std::string disassemble(const LuaChunk& chunk)
{
    return disassemble(chunk.main);
}

} // namespace th::script
