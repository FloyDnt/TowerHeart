#include <th/script/call_sites.hpp>

#include <array>
#include <iterator>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::script {

namespace {

/// A is an eight bit field, so a function addresses this many registers.
constexpr size_t kRegisters = 256;

constexpr std::string_view kJoin = "JOIN";
constexpr std::string_view kRegister = "REGISTER";

/// What the pass knows about one register.
struct Slot
{
    bool known = false;
    CallArgument value;
    u32 setPc = 0; // instruction that wrote it
    /// A folded global: the SETGLOBAL that wrote the literal it holds.
    bool folded = false;
    u32 globalPc = 0;
};

/// SETGLOBAL instructions per global name, over a function and its nested ones.
using GlobalWrites = std::unordered_map<std::string, u32>;

void countGlobalWrites(const LuaFunction& function, GlobalWrites& writes)
{
    for (const u32 word : function.code) {
        const Instruction in = decodeInstruction(word);
        if (in.known() && in.op() == OpCode::SetGlobal && in.bx < function.constants.size()) {
            ++writes[function.constants[in.bx].string];
        }
    }
    for (const LuaFunction& child : function.children) {
        countGlobalWrites(child, writes);
    }
}

/// The literal a global was set to, and where.
struct GlobalLiteral
{
    CallArgument value;
    u32 pc = 0;
};

CallArgument dynamic(std::string_view origin, std::string name = {})
{
    CallArgument out;
    out.kind = ArgKind::Dynamic;
    out.origin = origin;
    out.text = std::move(name);
    return out;
}

CallArgument constant(const LuaFunction& function, u32 index)
{
    CallArgument out;
    if (index >= function.constants.size()) {
        return dynamic("LOADK");
    }
    const LuaConstant& k = function.constants[index];
    switch (k.type) {
    case LuaType::String:
        out.kind = ArgKind::String;
        out.text = k.string;
        break;
    case LuaType::Number:
        out.kind = ArgKind::Number;
        out.number = k.number;
        break;
    case LuaType::Boolean:
        out.kind = ArgKind::Boolean;
        out.boolean = k.boolean;
        break;
    case LuaType::Nil: out.kind = ArgKind::Nil; break;
    }
    return out;
}

/// Running count of the jump targets up to and including each instruction, so
/// "does a target lie in (set, use]" is one subtraction. A target is where a
/// JMP, FORLOOP or TFORPREP lands, and the instruction after the one a test
/// or a LOADBOOL with C set skips.
std::vector<u32> targetCounts(const LuaFunction& function)
{
    const size_t n = function.code.size();
    std::vector<bool> target(n + 1, false);
    const auto mark = [&target, n](i64 pc) {
        if (pc >= 0 && static_cast<u64>(pc) <= n) {
            target[static_cast<size_t>(pc)] = true;
        }
    };
    for (size_t pc = 0; pc < n; ++pc) {
        const Instruction in = decodeInstruction(function.code[pc]);
        if (!in.known()) {
            continue;
        }
        switch (in.op()) {
        case OpCode::Jmp:
        case OpCode::ForLoop:
        case OpCode::TForPrep: mark(static_cast<i64>(pc) + 1 + in.sbx); break;
        case OpCode::Eq:
        case OpCode::Lt:
        case OpCode::Le:
        case OpCode::Test:
        case OpCode::TForLoop: mark(static_cast<i64>(pc) + 2); break;
        case OpCode::LoadBool:
            if (in.c != 0) {
                mark(static_cast<i64>(pc) + 2);
            }
            break;
        default: break;
        }
    }
    std::vector<u32> counts(n + 1, 0);
    u32 running = 0;
    for (size_t pc = 0; pc <= n; ++pc) {
        running += target[pc] ? 1 : 0;
        counts[pc] = running;
    }
    return counts;
}

class Pass
{
public:
    Pass(const LuaFunction& function, const GlobalWrites& writes)
        : m_function(function), m_writes(writes), m_targets(targetCounts(function))
    {}

    void run(CallFlow& out)
    {
        for (u32 pc = 0; pc < m_function.code.size(); ++pc) {
            const Instruction in = decodeInstruction(m_function.code[pc]);
            if (!in.known()) {
                write(in.a, dynamic("UNKNOWN"), pc);
                continue;
            }
            branch(in, pc, out.branches);
            step(in, pc, out.calls);
            pc += closureUpvalues(m_function, in);
        }
    }

    /// The globals the function writes with anything but a function it makes.
    [[nodiscard]] const std::set<std::string>& rewritten() const { return m_rewritten; }

private:
    /// The value of a register as the instruction at `pc` reads it: unknown
    /// when nothing wrote it, a join when a jump target lies between the
    /// write and the read.
    CallArgument read(u32 reg, u32 pc) const
    {
        if (reg >= kRegisters || !m_slots[reg].known) {
            return dynamic(kRegister);
        }
        const Slot& slot = m_slots[reg];
        if (slot.setPc < pc && m_targets[pc] - m_targets[slot.setPc] != 0) {
            return dynamic(kJoin);
        }
        if (slot.folded && m_targets[pc] - m_targets[slot.globalPc] != 0) {
            // another path may reach the read with the global unset
            return dynamic("GETGLOBAL", slot.value.global);
        }
        return slot.value;
    }

    void write(u32 reg, CallArgument value, u32 pc)
    {
        if (reg >= kRegisters) {
            return;
        }
        m_slots[reg].known = true;
        m_slots[reg].value = std::move(value);
        m_slots[reg].setPc = pc;
        m_slots[reg].folded = false;
    }

    /// An RK operand: a constant from kMaxStack on, a register below it.
    CallArgument rk(u32 operand, u32 pc) const
    {
        return operand >= kMaxStack ? constant(m_function, operand - kMaxStack) : read(operand, pc);
    }

    /// EQ, LT, LE and TEST, with what their operands hold.
    void branch(const Instruction& in, u32 pc, std::vector<Branch>& out) const
    {
        const OpCode op = in.op();
        if (op == OpCode::Eq || op == OpCode::Lt || op == OpCode::Le) {
            out.push_back(Branch{pc, op, in.a, rk(in.b, pc), rk(in.c, pc)});
        } else if (op == OpCode::Test) {
            out.push_back(Branch{pc, op, in.c, read(in.b, pc), {}});
        }
    }

    std::string globalName(u32 index) const
    {
        return index < m_function.constants.size() ? m_function.constants[index].string : std::string();
    }

    /// GETGLOBAL: the literal of the only write of the global when that write
    /// came first, else the read itself.
    void getGlobal(const Instruction& in, u32 pc)
    {
        std::string name = globalName(in.bx);
        const auto literal = m_literals.find(name);
        if (literal == m_literals.end()) {
            write(in.a, dynamic("GETGLOBAL", std::move(name)), pc);
            return;
        }
        CallArgument value = literal->second.value;
        value.origin = kFoldedGlobal;
        value.global = std::move(name);
        write(in.a, std::move(value), pc);
        if (in.a < kRegisters) {
            m_slots[in.a].folded = true;
            m_slots[in.a].globalPc = literal->second.pc;
        }
    }

    /// SETGLOBAL: a literal the chunk writes to that global and nothing else;
    /// a global given anything but a function the chunk makes is noted.
    void setGlobal(const Instruction& in, u32 pc)
    {
        std::string name = globalName(in.bx);
        CallArgument value = read(in.a, pc);
        if (value.kind != ArgKind::Dynamic || value.origin != opCodeName(static_cast<u8>(OpCode::Closure))) {
            m_rewritten.insert(name);
        }
        const auto writes = m_writes.find(name);
        if (writes == m_writes.end() || writes->second != 1) {
            return;
        }
        if (value.kind != ArgKind::Dynamic && value.origin.empty()) {
            m_literals[std::move(name)] = GlobalLiteral{std::move(value), pc};
        }
    }

    void forget(u32 from)
    {
        for (size_t reg = from; reg < kRegisters; ++reg) {
            m_slots[reg].known = false;
        }
    }

    void step(const Instruction& in, u32 pc, std::vector<CallSite>& out)
    {
        switch (in.op()) {
        case OpCode::Move: write(in.a, read(in.b, pc), pc); break;
        case OpCode::LoadK: write(in.a, constant(m_function, in.bx), pc); break;
        case OpCode::LoadBool: {
            CallArgument value;
            value.kind = ArgKind::Boolean;
            value.boolean = in.b != 0;
            write(in.a, value, pc);
            break;
        }
        case OpCode::LoadNil:
            for (u32 reg = in.a; reg <= static_cast<u32>(in.b) && reg < kRegisters; ++reg) {
                CallArgument value;
                value.kind = ArgKind::Nil;
                write(reg, value, pc);
            }
            break;
        case OpCode::GetGlobal: getGlobal(in, pc); break;
        case OpCode::SetGlobal: setGlobal(in, pc); break;
        case OpCode::Self:
            // R(A+1) := R(B); R(A) := R(B)[RK(C)]
            write(in.a + 1, read(in.b, pc), pc);
            write(in.a, dynamic("SELF"), pc);
            break;
        case OpCode::Test:
            // R(A) := R(B) on one path only, so the register is uncertain
            // afterwards unless it is its own source
            if (in.a != in.b) {
                write(in.a, dynamic("TEST"), pc);
            }
            break;
        case OpCode::Call:
        case OpCode::TailCall: call(in, pc, out); break;
        case OpCode::Return: forget(0); break;
        case OpCode::ForLoop: write(in.a, dynamic("FORLOOP"), pc); break;
        case OpCode::TForLoop:
            for (u32 reg = in.a + 2u; reg <= static_cast<u32>(in.a) + 2u + in.c; ++reg) {
                write(reg, dynamic("TFORLOOP"), pc);
            }
            break;
        case OpCode::TForPrep:
            write(in.a, dynamic("TFORPREP"), pc);
            write(in.a + 1, dynamic("TFORPREP"), pc);
            break;
        case OpCode::SetUpval:
        case OpCode::SetTable:
        case OpCode::SetList:
        case OpCode::SetListO:
        case OpCode::Close:
        case OpCode::Jmp:
        case OpCode::Eq:
        case OpCode::Lt:
        case OpCode::Le: break;
        case OpCode::GetUpval:
        case OpCode::GetTable:
        case OpCode::NewTable:
        case OpCode::Add:
        case OpCode::Sub:
        case OpCode::Mul:
        case OpCode::Div:
        case OpCode::Pow:
        case OpCode::Unm:
        case OpCode::Not:
        case OpCode::Concat:
        case OpCode::Closure: write(in.a, dynamic(opCodeName(in.opcode)), pc); break;
        }
    }

    void call(const Instruction& in, u32 pc, std::vector<CallSite>& out)
    {
        CallSite site;
        site.pc = pc;
        site.line = pc < m_function.lineInfo.size() ? m_function.lineInfo[pc] : 0;
        site.tail = in.op() == OpCode::TailCall;
        const CallArgument callee = read(in.a, pc);
        if (callee.kind == ArgKind::Dynamic && callee.origin == "GETGLOBAL") {
            site.function = callee.text;
        } else {
            site.origin = callee.kind == ArgKind::Dynamic || !callee.origin.empty() ? callee.origin : "LOADK";
        }
        if (in.b != 0) {
            for (u32 i = 1; i < in.b; ++i) {
                site.arguments.push_back(read(in.a + i, pc));
            }
        } else {
            // the arguments run to the top of the stack, which only the call
            // or vararg before this one knows; the registers the pass knows
            // above A are the ones it can name
            site.openEnded = true;
            for (u32 reg = in.a + 1; reg < kRegisters && m_slots[reg].known; ++reg) {
                site.arguments.push_back(read(reg, pc));
            }
        }
        // the first result says which call gave it: GetMetaInt("Buy_Spire")
        CallArgument result = dynamic("CALL");
        result.call = site.function;
        result.callPc = pc;
        if (!site.arguments.empty() && site.arguments[0].kind == ArgKind::String) {
            result.key = site.arguments[0].text;
        }
        out.push_back(std::move(site));
        // the results land in R(A) upwards and everything above them is free
        forget(in.a);
        if (in.c == 0 || in.c > 1) {
            write(in.a, std::move(result), pc);
        }
        for (u32 i = 1; i + 1 < in.c; ++i) {
            write(in.a + i, dynamic("CALL"), pc);
        }
    }

    const LuaFunction& m_function;
    const GlobalWrites& m_writes;
    std::unordered_map<std::string, GlobalLiteral> m_literals;
    std::set<std::string> m_rewritten;
    std::vector<u32> m_targets;
    std::array<Slot, kRegisters> m_slots{};
};

std::string quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    out += '"';
    return out;
}

void collectSites(const LuaFunction& function, const GlobalWrites& writes, std::vector<CallSite>& out)
{
    CallFlow flow;
    Pass(function, writes).run(flow);
    out.insert(out.end(), std::make_move_iterator(flow.calls.begin()), std::make_move_iterator(flow.calls.end()));
    for (const LuaFunction& child : function.children) {
        collectSites(child, writes, out);
    }
}

void collectRewritten(const LuaFunction& function, const GlobalWrites& writes, std::set<std::string>& out)
{
    CallFlow flow;
    Pass pass(function, writes);
    pass.run(flow);
    out.insert(pass.rewritten().begin(), pass.rewritten().end());
    for (const LuaFunction& child : function.children) {
        collectRewritten(child, writes, out);
    }
}

} // namespace

std::vector<CallSite> callSites(const LuaFunction& function)
{
    GlobalWrites writes;
    countGlobalWrites(function, writes);
    std::vector<CallSite> out;
    collectSites(function, writes, out);
    return out;
}

std::vector<CallSite> callSites(const LuaChunk& chunk)
{
    return callSites(chunk.main);
}

CallFlow callFlow(const LuaFunction& function)
{
    GlobalWrites writes;
    countGlobalWrites(function, writes);
    CallFlow flow;
    Pass(function, writes).run(flow);
    return flow;
}

std::set<std::string> rewrittenGlobals(const LuaFunction& function)
{
    GlobalWrites writes;
    countGlobalWrites(function, writes);
    std::set<std::string> out;
    collectRewritten(function, writes, out);
    return out;
}

namespace {

void collectValueReads(const LuaFunction& function, const GlobalWrites& writes, std::string_view name,
                       std::vector<i32>& out)
{
    // the GETGLOBALs of the name, by pc, with the register each one writes
    std::vector<std::pair<u32, u32>> reads;
    for (u32 pc = 0; pc < function.code.size(); ++pc) {
        const Instruction in = decodeInstruction(function.code[pc]);
        if (in.known() && in.op() == OpCode::GetGlobal && in.bx < function.constants.size() &&
            function.constants[in.bx].string == name) {
            reads.emplace_back(pc, in.a);
        }
    }
    CallFlow flow;
    Pass(function, writes).run(flow);
    std::vector<bool> called(reads.size(), false);
    for (const CallSite& call : flow.calls) {
        if (call.function != name) {
            continue;
        }
        // the read that fed the function register of the call: the last one
        // in front of it into that register
        const u32 callee = decodeInstruction(function.code[call.pc]).a;
        for (size_t i = reads.size(); i-- > 0;) {
            if (reads[i].first < call.pc && reads[i].second == callee) {
                called[i] = true;
                break;
            }
        }
    }
    for (size_t i = 0; i < reads.size(); ++i) {
        if (!called[i]) {
            const u32 pc = reads[i].first;
            out.push_back(pc < function.lineInfo.size() ? function.lineInfo[pc] : 0);
        }
    }
    for (const LuaFunction& child : function.children) {
        collectValueReads(child, writes, name, out);
    }
}

} // namespace

std::vector<i32> globalValueReads(const LuaFunction& function, std::string_view name)
{
    GlobalWrites writes;
    countGlobalWrites(function, writes);
    std::vector<i32> out;
    collectValueReads(function, writes, name, out);
    return out;
}

std::set<std::string> writtenGlobals(const LuaFunction& function)
{
    GlobalWrites writes;
    countGlobalWrites(function, writes);
    std::set<std::string> out;
    for (const auto& [name, count] : writes) {
        out.insert(name);
    }
    return out;
}

std::string argumentText(const CallArgument& argument)
{
    switch (argument.kind) {
    case ArgKind::String: return quoted(argument.text);
    case ArgKind::Number: return sourceNumberText(argument.number);
    case ArgKind::Boolean: return argument.boolean ? "true" : "false";
    case ArgKind::Nil: return "nil";
    case ArgKind::Dynamic: break;
    }
    return argument.text.empty() ? std::string("?") : "<" + argument.text + ">";
}

std::string callText(const CallSite& call)
{
    std::string out = call.global() ? call.function : "<" + std::string(call.origin) + ">";
    out += '(';
    for (size_t i = 0; i < call.arguments.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += argumentText(call.arguments[i]);
    }
    if (call.openEnded) {
        out += call.arguments.empty() ? "..." : ", ...";
    }
    out += ')';
    return out;
}

} // namespace th::script
