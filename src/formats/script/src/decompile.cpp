#include <th/script/lua50.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// Rebuilds the source of a chunk from the byte code the compiler of the game
// produced. The output is meant to compile back to the same bytes: every
// token that an instruction was filed under sits on the line of that
// instruction, the constants are met in the order of the constant table, and
// the shapes the code generator of Lua 5.0 gives each construct are
// recognised one by one rather than reconstructed from a general control
// flow graph.
namespace th::script {

namespace {

struct DecompileError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

[[noreturn]] void fail(const std::string& what)
{
    throw DecompileError(what);
}

/// The last source line a statement may sit on.
constexpr i32 kMaxLine = 100'000;

// Priorities of the operators, as the parser of Lua 5.0 has them: an operand
// needs parentheses when its own priority is below what its place demands.
constexpr int kPriorityOr = 1;
constexpr int kPriorityAnd = 2;
constexpr int kPriorityCompare = 3;
constexpr int kPriorityConcat = 5; // right associative: left 5, right 4
constexpr int kPriorityAdd = 6;
constexpr int kPriorityMul = 7;
constexpr int kPriorityUnary = 8;
constexpr int kPriorityAtom = 100;

constexpr int kFieldsPerFlush = 32; // SETLIST stores this many items per instruction

enum class ExprKind : u8
{
    Nil,
    True,
    False,
    Number,
    String,
    Global,
    Local,
    Index,
    Call,
    Binary,  // + - * /
    Compare, // == ~= < <= > >=
    Unary,   // - (arithmetic negation)
    Not,
    Concat,
    Table,
    And,
    Or,
    None, // no operand at all: the tail of a comparison used as a value
};

/// A node of an expression. `line` is the line of the instruction that
/// materialised the node, which the compiler files under the token consumed
/// right after the node: a leaf or an index carries the line its last token
/// (or the delimiter behind it) is on, an operator node the line of the last
/// token of its right operand. Zero when no instruction stands for the node.
struct Expr
{
    ExprKind kind = ExprKind::Nil;
    std::string text; // name, string value or operator
    f64 number = 0.0;
    std::vector<Expr> kids; // operands, arguments or items
    bool multret = false;   // a call that hands on all of its results
    int line = 0;

    static Expr make(ExprKind kind, std::string text = {})
    {
        Expr e;
        e.kind = kind;
        e.text = std::move(text);
        return e;
    }
};

enum class StmtKind : u8
{
    Call,
    Assign,
    Local,
    Return,
    If,
    While,
    Repeat,
    ForNum,
    Break,
};

struct Stmt
{
    StmtKind kind = StmtKind::Call;
    int line = 0;                          // line of the first instruction
    int lastLine = 0;                      // line of the instruction that ends it (its last token)
    std::vector<Expr> targets;             // Assign
    std::vector<std::string> names;        // Local, ForNum (the loop variable)
    std::vector<Expr> values;              // Call, Assign, Local, Return, ForNum (init, limit, step)
    std::vector<Expr> conds;               // If (one per branch), While, Repeat
    std::vector<int> condLines;            // If: line of each condition, While/Repeat: line of the condition
    std::vector<std::vector<Stmt>> blocks; // If: one per branch plus the else part, loops: the body
    /// If: for each branch, the line of the jump that closes it (the token
    /// consumed last before `else` or `elseif` gave it that line); 0 for a
    /// branch nothing jumps out of.
    std::vector<int> closeLines;
    bool hasElse = false;
};

// ---------------------------------------------------------------------------
// text of the leaves
// ---------------------------------------------------------------------------

bool isIdentifier(const std::string& text)
{
    static const char* const kReserved[] = {"and", "break",    "do",     "else", "elseif", "end",   "false",
                                            "for", "function", "if",     "in",   "local",  "nil",   "not",
                                            "or",  "repeat",   "return", "then", "true",   "until", "while"};
    if (text.empty() || (!std::isalpha(static_cast<unsigned char>(text[0])) && text[0] != '_')) {
        return false;
    }
    for (const char c : text) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
            return false;
        }
    }
    for (const char* word : kReserved) {
        if (text == word) {
            return false;
        }
    }
    return true;
}

/// The shortest numeral the compiler of the game reads back to `value`:
/// integral values print as integers, fractions with the fewest digits that
/// survive the float rounding of that compiler (or a plain double when the
/// value is not a float, which six chunks of another tool contain).
std::string stringLiteral(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text) {
        const unsigned char byte = static_cast<unsigned char>(c);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (byte < 0x20 || byte == 0x7F) {
                char escape[8];
                std::snprintf(escape, sizeof(escape), "\\%03d", byte);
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

int priorityOf(const Expr& e)
{
    switch (e.kind) {
    case ExprKind::Or: return kPriorityOr;
    case ExprKind::And: return kPriorityAnd;
    case ExprKind::Compare: return kPriorityCompare;
    case ExprKind::Concat: return kPriorityConcat;
    case ExprKind::Binary: return e.text == "+" || e.text == "-" ? kPriorityAdd : kPriorityMul;
    case ExprKind::Unary:
    case ExprKind::Not: return kPriorityUnary;
    default: return kPriorityAtom;
    }
}

// ---------------------------------------------------------------------------
// text laid out on lines
// ---------------------------------------------------------------------------

/// Tokens placed on absolute lines. A token asked for a line beyond the
/// current one starts that line; any other token continues the current line.
/// Only the lines that hold text are kept, the blank ones between them come
/// back in text().
class Writer
{
public:
    /// Makes sure the next token starts no earlier than `line`.
    void advance(int line)
    {
        if (m_lines.empty()) {
            m_current = std::max(line, 1);
            m_lines.emplace_back(m_current, std::string());
            m_fresh = true;
        } else if (line > m_current) {
            m_lines.emplace_back(line, std::string());
            m_current = line;
            m_fresh = true;
        }
    }

    void put(const std::string& text, int line, int depth)
    {
        advance(line);
        std::string& target = m_lines.back().second;
        if (m_fresh) {
            target.append(static_cast<size_t>(depth) * 4, ' ');
        } else if (!m_glue && !closes(text)) {
            target += ' ';
        }
        target += text;
        m_fresh = false;
        m_glue = opens(text);
    }

    /// No space in front of the next token.
    void glue() { m_glue = true; }

    int current() const { return m_current; }

    std::string text() const
    {
        std::string out;
        int next = 1;
        for (const auto& [number, l] : m_lines) {
            out.append(static_cast<size_t>(number - next), '\n');
            out += l;
            out += '\n';
            next = number + 1;
        }
        return out;
    }

private:
    static bool opens(const std::string& t) { return t == "(" || t == "[" || t == "{" || t == "."; }
    static bool closes(const std::string& t)
    {
        return t == ")" || t == "]" || t == "}" || t == "," || t == "." || t == ";";
    }

    std::vector<std::pair<int, std::string>> m_lines; // line number and text, ascending
    int m_current = 0;
    bool m_fresh = true;
    bool m_glue = false;
};

// ---------------------------------------------------------------------------
// the decompiler
// ---------------------------------------------------------------------------

/// A value an instruction left in a register and nothing has consumed yet.
struct Pending
{
    Expr expr;
    bool valid = false;
    int results = 1;   // a call that fills several registers, counted from here
    int callBase = -1; // register of the call this one is a further result of
};

/// One test of a condition: the comparison or TEST plus the jump behind it.
struct Unit
{
    int start = 0;  // first instruction computing its operands
    int testPc = 0; // EQ, LT, LE or TEST; -1 for a bare jump
    int jmpPc = 0;
    int target = 0;
};

class Decompiler
{
public:
    explicit Decompiler(const LuaFunction& f) : m_f(f)
    {
        m_code.reserve(f.code.size());
        for (const u32 word : f.code) {
            m_code.push_back(decodeInstruction(word));
        }
        checkOpcodes();
        checkLines();
        assignLocalRegisters();
        m_reg.resize(256);
    }

    std::string run()
    {
        const int n = size();
        if (n == 0) {
            fail("the function has no code");
        }
        // The compiler ends every function with RETURN 0 1 0; that one is
        // implicit, any other RETURN is a statement.
        const Instruction& last = m_code.back();
        int end = n;
        if (last.op() == OpCode::Return && last.a == 0 && last.b == 1) {
            end = n - 1;
        }
        std::vector<Stmt> body = parseBlock(0, end, -1);
        return emit(body, end < n ? line(n - 1) : -1);
    }

private:
    // --- the byte code -----------------------------------------------------

    int size() const { return static_cast<int>(m_code.size()); }
    /// The instruction at `pc`. Jump targets and register numbers come from
    /// the byte code, so every access is checked before it reads.
    const Instruction& at(int pc) const
    {
        if (pc < 0 || pc >= size()) {
            fail("pc " + std::to_string(pc) + " lies outside the " + std::to_string(size()) + " instructions");
        }
        return m_code[static_cast<size_t>(pc)];
    }
    int line(int pc) const
    {
        return pc >= 0 && static_cast<size_t>(pc) < m_f.lineInfo.size() ? m_f.lineInfo[static_cast<size_t>(pc)] : 0;
    }
    int jumpTarget(int pc) const { return pc + 1 + at(pc).sbx; }

    static bool isTest(OpCode op)
    {
        return op == OpCode::Eq || op == OpCode::Lt || op == OpCode::Le || op == OpCode::Test;
    }

    bool isLoadBool(int pc, int value, int skip) const
    {
        return pc >= 0 && pc < size() && at(pc).op() == OpCode::LoadBool && at(pc).b == value && at(pc).c == skip;
    }

    /// A jump that is not the second half of a test.
    bool isPlainJump(int pc) const
    {
        return pc >= 0 && pc < size() && at(pc).op() == OpCode::Jmp && !(pc > 0 && isTest(at(pc - 1).op()));
    }

    /// Where a chain of plain forward jumps starting at `pc` ends up. The
    /// compiler threads a jump that would land on a jump it is about to code
    /// straight through it, so a target is often the far end of such a chain
    /// rather than the place the code structure points at. Only forward jumps
    /// take part: a loop's jump back is patched on its own.
    int chainEnd(int pc) const
    {
        int p = pc;
        for (int hops = 0; hops < 64 && isPlainJump(p) && jumpTarget(p) > p; ++hops) {
            p = jumpTarget(p);
        }
        return p;
    }

    /// Whether a jump to `target` stands for the place `expected`: either it
    /// lands there, or `expected` holds a plain jump that leads to `target`.
    bool means(int target, int expected) const
    {
        return target == expected || (isPlainJump(expected) && chainEnd(expected) == target);
    }

    /// The places a jump to `target` can stand for, from `from` on and up to
    /// the end of the block (a jump standing right at the end belongs to the
    /// enclosing statement and may have absorbed the jumps out of this one),
    /// nearest first: every plain jump on the way that leads to the target,
    /// and the target itself.
    std::vector<int> meanings(int target, int from, int end) const
    {
        std::vector<int> out;
        std::vector<int> overNothing; // a jump to the next instruction is an empty else part first
        for (int p = from; p < target && p <= end; ++p) {
            if (isPlainJump(p) && chainEnd(p) == target) {
                (jumpTarget(p) == p + 1 ? overNothing : out).push_back(p);
            }
        }
        if (target <= end) {
            out.push_back(target);
        }
        out.insert(out.end(), overNothing.begin(), overNothing.end());
        return out;
    }

    /// The text keeps every statement on the line it came from, so a line far
    /// beyond any script (the game's go up to 1 135) is broken line info, not
    /// a reason to write that many blank lines.
    void checkLines() const
    {
        for (size_t pc = 0; pc < m_f.lineInfo.size(); ++pc) {
            if (m_f.lineInfo[pc] > kMaxLine) {
                fail("line " + std::to_string(m_f.lineInfo[pc]) + " at pc " + std::to_string(pc) + " lies past line " +
                     std::to_string(kMaxLine));
            }
        }
    }

    void checkOpcodes() const
    {
        for (int pc = 0; pc < size(); ++pc) {
            const Instruction& in = at(pc);
            if (!in.known()) {
                fail("unknown opcode " + std::to_string(in.opcode) + " at pc " + std::to_string(pc));
            }
            switch (in.op()) {
            case OpCode::GetUpval:
            case OpCode::SetUpval:
            case OpCode::SetTable:
            case OpCode::Self:
            case OpCode::Pow:
            case OpCode::TailCall:
            case OpCode::TForLoop:
            case OpCode::TForPrep:
            case OpCode::SetListO:
            case OpCode::Close:
            case OpCode::Closure:
                fail("opcode " + std::string(opCodeName(in.opcode)) + " not used by the game (pc " +
                     std::to_string(pc) + ")");
            default: break;
            }
            if (in.op() == OpCode::Jmp || in.op() == OpCode::ForLoop) {
                const int target = jumpTarget(pc);
                if (target < 0 || target > size()) {
                    fail("jump at pc " + std::to_string(pc) + " leaves the function");
                }
            }
        }
        if (!m_f.children.empty()) {
            fail("opcode CLOSURE not used by the game (nested functions)");
        }
        if (m_f.numUpvalues != 0 || !m_f.upvalues.empty()) {
            fail("opcode GETUPVAL not used by the game (upvalues)");
        }
        if (m_f.numParams != 0 || m_f.isVararg) {
            fail("a function with parameters is not a main chunk");
        }
    }

    // --- locals --------------------------------------------------------------

    /// Locals form a stack: the register of one is the number of locals that
    /// are still alive when it starts, which is the count of earlier ones
    /// whose range reaches its first instruction. A range that ends exactly
    /// there still counts: every declaration emits code, so an earlier local
    /// that had gone out of scope before it would have ended earlier.
    void assignLocalRegisters()
    {
        const size_t n = m_f.locals.size();
        m_localReg.assign(n, 0);
        for (size_t i = 0; i < n; ++i) {
            const LuaLocal& local = m_f.locals[i];
            int reg = 0;
            for (size_t j = 0; j < i; ++j) {
                const LuaLocal& other = m_f.locals[j];
                if (other.startPc <= local.startPc && local.startPc <= other.endPc) {
                    ++reg;
                }
            }
            m_localReg[i] = reg;
        }
    }

    /// The local that owns `reg` at `pc`, if any.
    std::optional<size_t> localAt(int reg, int pc) const
    {
        for (size_t i = 0; i < m_f.locals.size(); ++i) {
            const LuaLocal& local = m_f.locals[i];
            if (m_localReg[i] == reg && local.startPc <= pc && pc < local.endPc) {
                return i;
            }
        }
        return std::nullopt;
    }

    std::vector<size_t> localsStartingAt(int pc) const
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < m_f.locals.size(); ++i) {
            if (m_f.locals[i].startPc == pc) {
                out.push_back(i);
            }
        }
        return out;
    }

    bool localStartsAt(int pc) const
    {
        for (const LuaLocal& local : m_f.locals) {
            if (local.startPc == pc) {
                return true;
            }
        }
        return false;
    }

    /// Whether the instruction at `pc` writes a register a local owns there.
    bool writesLocal(int pc) const
    {
        const Instruction& in = at(pc);
        switch (in.op()) {
        case OpCode::LoadK:
        case OpCode::LoadBool:
        case OpCode::GetGlobal:
        case OpCode::GetTable:
        case OpCode::Move:
        case OpCode::NewTable:
        case OpCode::Add:
        case OpCode::Sub:
        case OpCode::Mul:
        case OpCode::Div:
        case OpCode::Unm:
        case OpCode::Not:
        case OpCode::Concat: return localAt(in.a, pc).has_value();
        case OpCode::LoadNil:
            for (int r = in.a; r <= static_cast<int>(in.b); ++r) {
                if (localAt(r, pc)) {
                    return true;
                }
            }
            return false;
        default: return false;
        }
    }

    /// Instructions that only produce a value into a register, as opposed to
    /// the ones that end a statement or steer the control flow.
    bool isValueInstruction(int pc) const
    {
        const Instruction& in = at(pc);
        switch (in.op()) {
        case OpCode::LoadK:
        case OpCode::LoadNil:
        case OpCode::GetGlobal:
        case OpCode::GetTable:
        case OpCode::Move:
        case OpCode::NewTable:
        case OpCode::SetList:
        case OpCode::Add:
        case OpCode::Sub:
        case OpCode::Mul:
        case OpCode::Div:
        case OpCode::Unm:
        case OpCode::Not:
        case OpCode::Concat: return true;
        case OpCode::LoadBool: return in.c == 0;
        case OpCode::Call: return in.c != 1;
        default: return false;
        }
    }

    /// A value instruction that belongs to the statement still being built:
    /// it writes a temporary and declares no local.
    bool continuesStatement(int pc) const
    {
        return isValueInstruction(pc) && !writesLocal(pc) && !localStartsAt(pc + 1);
    }

    // --- registers -----------------------------------------------------------

    /// A constant as an expression; `ln` is the line of the instruction that
    /// loads it, 0 for an RK operand that no instruction stands for.
    Expr constant(u64 index, int pc, int ln) const
    {
        if (index >= m_f.constants.size()) {
            fail("constant " + std::to_string(index) + " out of range at pc " + std::to_string(pc));
        }
        const LuaConstant& k = m_f.constants[static_cast<size_t>(index)];
        Expr e;
        e.line = ln;
        switch (k.type) {
        case LuaType::Nil: e.kind = ExprKind::Nil; break;
        case LuaType::Boolean: e.kind = k.boolean ? ExprKind::True : ExprKind::False; break;
        case LuaType::Number:
            if (k.number < 0) {
                // A negative numeral is the unary minus of a positive one; the
                // compiler folds it, adding both to the constant table.
                e.kind = ExprKind::Unary;
                Expr positive = Expr::make(ExprKind::Number);
                positive.number = -k.number;
                e.kids.push_back(std::move(positive));
            } else {
                e.kind = ExprKind::Number;
                e.number = k.number;
            }
            break;
        case LuaType::String:
            e.kind = ExprKind::String;
            e.text = k.string;
            break;
        }
        return e;
    }

    std::string globalName(u64 index, int pc) const
    {
        const Expr k = constant(index, pc, 0);
        if (k.kind != ExprKind::String) {
            fail("the name of a global is not a string at pc " + std::to_string(pc));
        }
        if (!isIdentifier(k.text)) {
            // One chunk of the game had a letter of a name zeroed in the byte
            // code by hand; no source spells such a global.
            fail("the name of global " + std::to_string(index) + " is not an identifier at pc " + std::to_string(pc));
        }
        return k.text;
    }

    /// Takes the value of a register: the local that owns it, or the pending
    /// value an earlier instruction left there, which is consumed.
    Expr takeRegister(int reg, int pc)
    {
        if (const std::optional<size_t> local = localAt(reg, pc)) {
            return Expr::make(ExprKind::Local, m_f.locals[*local].name);
        }
        Pending& p = regAt(reg);
        if (!p.valid) {
            fail("register " + std::to_string(reg) + " holds no value at pc " + std::to_string(pc));
        }
        if (p.callBase >= 0) {
            fail("register " + std::to_string(reg) + " is a further result of a call at pc " + std::to_string(pc));
        }
        Expr e = std::move(p.expr);
        p = Pending{};
        return e;
    }

    /// The value a store takes out of `reg`: a further result of a call has
    /// no expression of its own, the call before it stands for all of them.
    std::optional<Expr> takeStored(int reg, int pc)
    {
        Pending& p = regAt(reg);
        if (p.valid && p.callBase >= 0) {
            p = Pending{};
            return std::nullopt;
        }
        return takeRegister(reg, pc);
    }

    /// An RK operand: a constant from 250 on, a register below.
    Expr takeRK(u16 value, int pc)
    {
        return value >= kMaxStack ? constant(value - kMaxStack, pc, 0) : takeRegister(value, pc);
    }

    Pending& regAt(int reg)
    {
        if (reg < 0 || static_cast<size_t>(reg) >= m_reg.size()) {
            fail("register " + std::to_string(reg) + " lies outside the " + std::to_string(m_reg.size()) +
                 " registers");
        }
        return m_reg[static_cast<size_t>(reg)];
    }

    void setRegister(int reg, Expr expr, int results = 1)
    {
        Pending& p = regAt(reg);
        p = Pending{};
        p.expr = std::move(expr);
        p.valid = true;
        p.results = results;
        for (int i = 1; i < results; ++i) {
            Pending& more = regAt(reg + i);
            more = Pending{};
            more.valid = true;
            more.callBase = reg;
        }
    }

    /// The pending temporaries from `first` upwards, in register order, as the
    /// arguments of an open call or the values of an open return take them.
    std::vector<Expr> takeFrom(int first, int pc)
    {
        std::vector<Expr> out;
        for (int reg = first; reg < static_cast<int>(m_reg.size()) && m_reg[static_cast<size_t>(reg)].valid; ++reg) {
            if (m_reg[static_cast<size_t>(reg)].callBase >= 0) {
                continue;
            }
            out.push_back(takeRegister(reg, pc));
        }
        return out;
    }

    void expectNoPending(int pc) const
    {
        for (size_t reg = 0; reg < m_reg.size(); ++reg) {
            if (m_reg[reg].valid) {
                fail("register " + std::to_string(reg) + " is left holding a value at pc " + std::to_string(pc));
            }
        }
    }

    void clearPending()
    {
        for (Pending& p : m_reg) {
            p = Pending{};
        }
    }

    int lowestPending() const
    {
        for (size_t reg = 0; reg < m_reg.size(); ++reg) {
            if (m_reg[reg].valid) {
                return static_cast<int>(reg);
            }
        }
        return -1;
    }

    /// Gives `e` the line of the instruction that consumed it when nothing
    /// materialised it on its own.
    static void hintLine(Expr& e, int ln)
    {
        if (e.line == 0) {
            e.line = ln;
        }
    }

    // --- one instruction ------------------------------------------------------

    /// Runs the value instruction at `pc` into the registers. Stores into a
    /// local and other statement ends return the statement.
    std::optional<Stmt> step(int pc)
    {
        const Instruction& in = at(pc);
        const int ln = line(pc);
        auto assignLocal = [&](int reg, Expr value) -> std::optional<Stmt> {
            const std::optional<size_t> local = localAt(reg, pc);
            if (!local) {
                setRegister(reg, std::move(value));
                return std::nullopt;
            }
            Stmt s;
            s.kind = StmtKind::Assign;
            s.line = ln;
            s.lastLine = ln;
            s.targets.push_back(Expr::make(ExprKind::Local, m_f.locals[*local].name));
            s.values.push_back(std::move(value));
            return s;
        };
        auto leaf = [&](ExprKind kind) {
            Expr e = Expr::make(kind);
            e.line = ln;
            return e;
        };

        switch (in.op()) {
        case OpCode::Move: {
            // A copy out of a local into a temporary, or a store into a local.
            if (const std::optional<size_t> local = localAt(in.a, pc)) {
                Stmt s;
                s.kind = StmtKind::Assign;
                s.line = ln;
                s.lastLine = ln;
                s.targets.push_back(Expr::make(ExprKind::Local, m_f.locals[*local].name));
                if (std::optional<Expr> value = takeStored(in.b, pc)) {
                    s.values.push_back(std::move(*value));
                }
                return s;
            }
            if (!localAt(in.b, pc)) {
                fail("MOVE between two temporaries at pc " + std::to_string(pc));
            }
            Expr copy = takeRegister(in.b, pc);
            copy.line = ln;
            setRegister(in.a, std::move(copy));
            return std::nullopt;
        }
        case OpCode::LoadK: return assignLocal(in.a, constant(in.bx, pc, ln));
        case OpCode::LoadBool:
            if (in.c != 0) {
                fail("LOADBOOL that skips an instruction outside a comparison at pc " + std::to_string(pc));
            }
            return assignLocal(in.a, leaf(in.b ? ExprKind::True : ExprKind::False));
        case OpCode::LoadNil: {
            if (localAt(in.a, pc)) {
                if (in.b != in.a) {
                    fail("LOADNIL over several locals at pc " + std::to_string(pc));
                }
                return assignLocal(in.a, leaf(ExprKind::Nil));
            }
            for (int reg = in.a; reg <= static_cast<int>(in.b); ++reg) {
                setRegister(reg, leaf(ExprKind::Nil));
            }
            return std::nullopt;
        }
        case OpCode::GetGlobal: {
            Expr e = Expr::make(ExprKind::Global, globalName(in.bx, pc));
            e.line = ln;
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::GetTable: {
            Expr e = leaf(ExprKind::Index);
            e.kids.push_back(takeRegister(in.b, pc));
            e.kids.push_back(takeRK(in.c, pc));
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::NewTable: {
            Expr e = leaf(ExprKind::Table);
            e.line = 0; // the closing brace is placed by SETLIST, or follows the items
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::SetList: {
            Pending& table = regAt(in.a);
            if (!table.valid || table.expr.kind != ExprKind::Table) {
                fail("SETLIST without a table under construction at pc " + std::to_string(pc));
            }
            const int count = static_cast<int>(in.bx % kFieldsPerFlush) + 1;
            for (int i = 1; i <= count; ++i) {
                table.expr.kids.push_back(takeRegister(in.a + i, pc));
            }
            table.expr.line = ln;
            return std::nullopt;
        }
        case OpCode::Add:
        case OpCode::Sub:
        case OpCode::Mul:
        case OpCode::Div: {
            static const char* const kOps[] = {"+", "-", "*", "/"};
            Expr e = leaf(ExprKind::Binary);
            e.text = kOps[in.opcode - static_cast<u8>(OpCode::Add)];
            e.kids.push_back(takeRK(in.b, pc));
            e.kids.push_back(takeRK(in.c, pc));
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::Unm: {
            Expr e = leaf(ExprKind::Unary);
            e.kids.push_back(takeRegister(in.b, pc));
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::Not: {
            Expr e = leaf(ExprKind::Not);
            e.kids.push_back(takeRegister(in.b, pc));
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::Concat: {
            Expr e = leaf(ExprKind::Concat);
            for (int reg = in.b; reg <= static_cast<int>(in.c); ++reg) {
                e.kids.push_back(takeRegister(reg, pc));
            }
            return assignLocal(in.a, std::move(e));
        }
        case OpCode::Call: {
            Expr call = Expr::make(ExprKind::Call); // filed under the line of `(`, not its last token
            call.kids.push_back(takeRegister(in.a, pc));
            if (in.b == 0) {
                // Open call: the arguments run up to the top of the stack,
                // the last of them a call handing on all of its results.
                std::vector<Expr> args = takeFrom(in.a + 1, pc);
                if (args.empty() || !args.back().multret) {
                    fail("open CALL without an open argument at pc " + std::to_string(pc));
                }
                for (Expr& arg : args) {
                    call.kids.push_back(std::move(arg));
                }
            } else {
                for (int reg = in.a + 1; reg < in.a + static_cast<int>(in.b); ++reg) {
                    call.kids.push_back(takeRegister(reg, pc));
                }
            }
            if (in.c == 1) {
                Stmt s;
                s.kind = StmtKind::Call;
                s.line = ln;
                s.lastLine = ln;
                s.values.push_back(std::move(call));
                return s;
            }
            call.multret = in.c == 0;
            setRegister(in.a, std::move(call), in.c == 0 ? 1 : static_cast<int>(in.c) - 1);
            return std::nullopt;
        }
        case OpCode::SetGlobal: {
            Stmt s;
            s.kind = StmtKind::Assign;
            s.line = ln;
            s.lastLine = ln;
            s.targets.push_back(Expr::make(ExprKind::Global, globalName(in.bx, pc)));
            if (std::optional<Expr> value = takeStored(in.a, pc)) {
                s.values.push_back(std::move(*value));
            }
            return s;
        }
        case OpCode::Return: {
            Stmt s;
            s.kind = StmtKind::Return;
            s.line = ln;
            s.lastLine = ln;
            if (in.b == 0) {
                s.values = takeFrom(in.a, pc);
            } else {
                for (int reg = in.a; reg < in.a + static_cast<int>(in.b) - 1; ++reg) {
                    s.values.push_back(takeRegister(reg, pc));
                }
            }
            return s;
        }
        default: fail("unexpected " + std::string(opCodeName(in.opcode)) + " at pc " + std::to_string(pc));
        }
    }

    // --- statements -----------------------------------------------------------

    /// The statements of [start, end). `loopExit` is where a break of the
    /// enclosing loop jumps to, -1 outside loops.
    std::vector<Stmt> parseBlock(int start, int end, int loopExit)
    {
        std::vector<Stmt> out;
        int pc = start;
        while (pc < end) {
            const int next = parseStatement(pc, end, loopExit, out);
            if (next <= pc) {
                fail("no progress at pc " + std::to_string(pc));
            }
            pc = next;
        }
        expectNoPending(end);
        return out;
    }

    /// One statement starting at `pc`, whatever its kind; returns the pc
    /// behind it. A statement begins with the code of its first operands, so
    /// the shape is read off what follows that code.
    int parseStatement(int pc, int end, int loopExit, std::vector<Stmt>& out)
    {
        const Instruction& in = at(pc);
        if (in.op() == OpCode::Jmp) {
            if (jumpTarget(pc) > pc && whileEnd(pc, end) >= 0) {
                return parseWhile(pc, end, out);
            }
            if (loopExit >= 0 && means(jumpTarget(pc), loopExit)) {
                Stmt s;
                s.kind = StmtKind::Break;
                s.line = line(pc);
                s.lastLine = s.line;
                out.push_back(std::move(s));
                return pc + 1;
            }
            if (jumpTarget(pc) > pc && jumpTarget(pc) <= end) {
                // A plain jump over code: `if false then ... end` is the one
                // statement that leaves exactly this, and `if true then A
                // else B end` gives the same bytes.
                Stmt s;
                s.kind = StmtKind::If;
                s.line = line(pc);
                s.lastLine = s.line;
                s.conds.push_back(Expr::make(ExprKind::False));
                s.condLines.push_back(s.line);
                s.blocks.push_back(parseBlock(pc + 1, jumpTarget(pc), loopExit));
                s.closeLines.push_back(0);
                out.push_back(std::move(s));
                return jumpTarget(pc);
            }
            fail("unexpected jump at pc " + std::to_string(pc));
        }
        if (in.op() == OpCode::ForLoop) {
            fail("FORLOOP without its loop at pc " + std::to_string(pc));
        }
        const int until = repeatEnd(pc, end);
        if (until >= 0) {
            return parseRepeat(pc, until, out);
        }
        const int header = forHeaderFrom(pc, end);
        if (header >= 0) {
            return parseFor(pc, header, out);
        }
        std::vector<Unit> units = scanUnits(pc, end);
        if (!units.empty()) {
            size_t m = conditionLength(units);
            if (m > 0) {
                m = nestedSplit(units, m, end);
                units.resize(m);
                return parseIf(pc, units, end, loopExit, out);
            }
        }
        return parseSimple(pc, end, out);
    }

    /// One plain statement starting at `start`: value instructions up to the
    /// store, call or return that ends it, plus the locals it declares.
    int parseSimple(int start, int end, std::vector<Stmt>& out)
    {
        int pc = start;
        while (pc < end) {
            const Instruction& in = at(pc);
            if (isTest(in.op()) && pc + 1 < end && at(pc + 1).op() == OpCode::Jmp) {
                // A value built out of and/or or a comparison, inside the statement.
                pc = parseValueLogic(pc);
                if (const std::optional<size_t> local = localAt(m_valueDest, pc - 1)) {
                    // The short circuit stored straight into a local: `x = x or y`.
                    Pending& p = regAt(m_valueDest);
                    Stmt s;
                    s.kind = StmtKind::Assign;
                    s.line = line(start);
                    s.lastLine = line(pc - 1);
                    s.targets.push_back(Expr::make(ExprKind::Local, m_f.locals[*local].name));
                    s.values.push_back(std::move(p.expr));
                    p = Pending{};
                    out.push_back(std::move(s));
                    declareLocals(pc, start, out);
                    return pc;
                }
                if (declareLocals(pc, start, out)) {
                    return pc; // `local z = x and y`: the value went into the new local
                }
                continue;
            }
            std::optional<Stmt> stmt = step(pc);
            ++pc;
            if (stmt) {
                stmt->line = line(start);
                if (stmt->kind == StmtKind::Assign) {
                    pc = gatherAssignment(*stmt, pc, end);
                }
                out.push_back(std::move(*stmt));
                declareLocals(pc, start, out);
                return pc;
            }
            if (declareLocals(pc, start, out)) {
                return pc;
            }
        }
        fail("the code ends in the middle of a statement at pc " + std::to_string(pc));
    }

    /// Locals that start right at `pc` were declared by the statement that
    /// began at `start`; their initial values are the pending registers. A
    /// run of declarations without values shares one LOADNIL, so several
    /// statements may end here at once and come out as one.
    bool declareLocals(int pc, int start, std::vector<Stmt>& out)
    {
        const std::vector<size_t> locals = localsStartingAt(pc);
        if (locals.empty()) {
            return false;
        }
        Stmt s;
        s.kind = StmtKind::Local;
        s.line = line(start);
        s.lastLine = line(pc - 1);
        bool allNil = true;
        for (const size_t index : locals) {
            s.names.push_back(m_f.locals[index].name);
        }
        for (const size_t index : locals) {
            const int reg = m_localReg[index];
            Pending& p = regAt(reg);
            if (!p.valid) {
                continue; // no initialiser at all
            }
            if (p.callBase >= 0) {
                p = Pending{}; // a further result of the call before it
                continue;
            }
            allNil = allNil && p.expr.kind == ExprKind::Nil;
            s.values.push_back(std::move(p.expr));
            p = Pending{};
        }
        if (allNil && s.values.size() == s.names.size()) {
            s.values.clear(); // `local a, b` is the same LOADNIL as `local a, b = nil, nil`
        }
        out.push_back(std::move(s));
        return true;
    }

    /// A store with temporaries still pending below it is one of several
    /// stores of a multiple assignment, written back to front.
    int gatherAssignment(Stmt& stmt, int pc, int end)
    {
        while (lowestPending() >= 0 && pc < end) {
            const Instruction& in = at(pc);
            Expr target;
            int valueReg = in.a;
            if (in.op() == OpCode::SetGlobal) {
                target = Expr::make(ExprKind::Global, globalName(in.bx, pc));
            } else if (in.op() == OpCode::Move && localAt(in.a, pc)) {
                target = Expr::make(ExprKind::Local, m_f.locals[*localAt(in.a, pc)].name);
                valueReg = in.b;
            } else {
                fail("values left pending after a store at pc " + std::to_string(pc));
            }
            if (std::optional<Expr> value = takeStored(valueReg, pc)) {
                stmt.values.insert(stmt.values.begin(), std::move(*value));
            }
            stmt.targets.insert(stmt.targets.begin(), std::move(target));
            ++pc;
        }
        return pc;
    }

    // --- conditions -----------------------------------------------------------

    /// The run of tests starting at `pc`: each unit is its operand code, the
    /// test and the jump. Stops at the first instruction that cannot belong
    /// to a condition. With `skipValues` a test that only computes a value
    /// (and/or, a comparison turned into a boolean) counts as operand code
    /// together with everything up to the end of that value.
    std::vector<Unit> scanUnits(int pc, int end, bool skipValues = true) const
    {
        std::vector<Unit> units;
        int start = pc;
        while (true) {
            int p = start;
            while (p < end) {
                if (continuesStatement(p)) {
                    ++p;
                    continue;
                }
                std::optional<int> valueEnd;
                if (skipValues && p + 1 < end && isTest(at(p).op()) && at(p + 1).op() == OpCode::Jmp) {
                    valueEnd = valueLogicEnd(p);
                }
                if (!valueEnd || *valueEnd > end) {
                    break;
                }
                p = *valueEnd;
            }
            if (p + 1 >= end || !isTest(at(p).op()) || at(p + 1).op() != OpCode::Jmp) {
                break;
            }
            Unit u;
            u.start = start;
            u.testPc = p;
            u.jmpPc = p + 1;
            u.target = jumpTarget(p + 1);
            units.push_back(u);
            start = p + 2;
        }
        return units;
    }

    /// Where the value logic starting with the test at `p` ends, or nothing
    /// when the tests from `p` steer statements instead. The run of tests is
    /// a value when its farthest jump lands on the LOADBOOL pair (or right
    /// behind it), when a TEST stores into a register other than the one it
    /// tests, or when the code right before the farthest target still
    /// computes into a temporary.
    std::optional<int> valueLogicEnd(int p) const
    {
        int start = p;
        int lastJump = -1;
        int final = 0;
        bool storesElsewhere = false;
        while (true) {
            int q = start;
            while (q < size() && continuesStatement(q)) {
                ++q;
            }
            if (q + 1 >= size() || !isTest(at(q).op()) || at(q + 1).op() != OpCode::Jmp) {
                return std::nullopt;
            }
            const int target = jumpTarget(q + 1);
            if (target <= q) {
                return std::nullopt; // a loop, never a value
            }
            lastJump = q + 1;
            final = std::max(final, target);
            if (at(q).op() == OpCode::Test && at(q).a != at(q).b) {
                storesElsewhere = true;
            }
            for (int r = final - 2; r <= final; ++r) {
                if (isLoadBool(r, 0, 1) && isLoadBool(r + 1, 1, 0)) {
                    return r + 2;
                }
            }
            if (storesElsewhere) {
                return final;
            }
            if (final - 1 > lastJump && isValueInstruction(final - 1) && !writesLocal(final - 1) &&
                !localStartsAt(final)) {
                return final;
            }
            start = q + 2;
        }
    }

    /// How many of the scanned units form the condition of one `if`: the
    /// longest prefix whose jumps all go to the block that follows it, to the
    /// exit of the last unit, or to the start of a later unit of the prefix
    /// (not the very next one: a jump over nothing is an empty then part).
    size_t conditionLength(const std::vector<Unit>& units) const
    {
        for (size_t m = units.size(); m >= 1; --m) {
            const int trueTarget = units[m - 1].jmpPc + 1;
            const int falseTarget = units[m - 1].target;
            if (falseTarget < trueTarget) {
                continue;
            }
            bool ok = true;
            for (size_t i = 0; i + 1 < m && ok; ++i) {
                const int t = units[i].target;
                if (means(t, trueTarget) || t == falseTarget) {
                    continue;
                }
                bool internal = false;
                for (size_t k = i + 2; k < m; ++k) {
                    internal = internal || units[k].start == t;
                }
                ok = internal;
            }
            if (ok) {
                return m;
            }
        }
        return 0;
    }

    /// `if a then if b then ... end end` compiles like `if a and b then`; the
    /// lines tell them apart. When the tests of a condition sit on different
    /// lines, have no else part and all fail to the same place, the outer if
    /// keeps the tests up to the line break and the rest becomes a nested
    /// statement. Returns how many units the outer if keeps.
    size_t nestedSplit(const std::vector<Unit>& units, size_t m, int end) const
    {
        const int falseTarget = units[m - 1].target;
        const std::vector<int> ends = meanings(falseTarget, units[m - 1].jmpPc + 1, end);
        const int f = ends.empty() ? falseTarget : ends.front();
        if (f > units[m - 1].jmpPc + 1 && isPlainJump(f - 1) && jumpTarget(f - 1) >= f) {
            return m; // an else part binds the whole condition together
        }
        for (size_t i = 0; i + 1 < m; ++i) {
            if (line(units[i + 1].start) <= line(units[i].testPc)) {
                continue;
            }
            const std::vector<Unit> prefix(units.begin(), units.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            if (conditionLength(prefix) != i + 1 || prefix.back().target != falseTarget) {
                return m;
            }
            for (size_t k = i + 1; k < m; ++k) {
                if (units[k].target != falseTarget) {
                    return m;
                }
            }
            return i + 1;
        }
        return m;
    }

    /// The test of a unit as the condition under which its jump is taken
    /// (`jump` true) or is not taken.
    Expr unitCondition(const Unit& u, bool jump)
    {
        if (u.testPc < 0) {
            Expr e = Expr::make(jump ? ExprKind::True : ExprKind::False);
            e.line = line(u.jmpPc);
            return e;
        }
        const Instruction& in = at(u.testPc);
        const int pc = u.testPc;
        if (in.op() == OpCode::Test) {
            Expr operand = takeRegister(in.b, pc);
            hintLine(operand, line(pc));
            // TEST jumps when the truth of the register equals C.
            const bool positive = (in.c != 0) == jump;
            if (positive) {
                return operand;
            }
            Expr e = Expr::make(ExprKind::Not);
            e.line = line(pc);
            e.kids.push_back(std::move(operand));
            return e;
        }
        Expr left = takeRK(in.b, pc);
        Expr right = takeRK(in.c, pc);
        // A comparison jumps when its result equals A.
        const bool holds = (in.a != 0) == jump;
        Expr e = Expr::make(ExprKind::Compare);
        e.line = line(pc);
        if (in.op() == OpCode::Eq) {
            e.text = holds ? "==" : "~=";
            e.kids.push_back(std::move(left));
            e.kids.push_back(std::move(right));
            return e;
        }
        // `a > b` is coded as `b < a`: the operand parsed first sits in the
        // lower register (or the earlier constant), so a right operand that
        // was evaluated first gives the swapped form back.
        const bool swapped = evaluatedBefore(in.c, in.b, pc);
        if (swapped) {
            e.text = in.op() == OpCode::Lt ? ">" : ">=";
            e.kids.push_back(std::move(right));
            e.kids.push_back(std::move(left));
        } else {
            e.text = in.op() == OpCode::Lt ? "<" : "<=";
            e.kids.push_back(std::move(left));
            e.kids.push_back(std::move(right));
        }
        if (holds) {
            return e;
        }
        Expr negated = Expr::make(ExprKind::Not);
        negated.line = line(pc);
        negated.kids.push_back(std::move(e));
        return negated;
    }

    /// Whether RK operand `first` was evaluated before `second` at `pc`:
    /// registers by their number, constants by their first use.
    bool evaluatedBefore(u16 first, u16 second, int pc) const
    {
        const bool firstK = first >= kMaxStack;
        const bool secondK = second >= kMaxStack;
        if (!firstK && !secondK) {
            return first < second;
        }
        if (firstK && secondK) {
            return first < second; // constants are numbered in the order they were met
        }
        // One constant, one register: the constant came first when its index
        // is below every constant the register's code introduced.
        const u16 k = firstK ? first : second;
        const int reg = firstK ? second : first;
        const std::optional<int> lowest = lowestConstantBefore(reg, pc);
        const bool constantFirst = lowest ? static_cast<int>(k - kMaxStack) < *lowest : false;
        return firstK ? constantFirst : !constantFirst;
    }

    /// The smallest constant index the instructions computing `reg` before
    /// `pc` refer to, scanning back over the current statement.
    std::optional<int> lowestConstantBefore(int reg, int pc) const
    {
        std::optional<int> lowest;
        for (int p = pc - 1; p >= 0 && isValueInstruction(p); --p) {
            const Instruction& in = at(p);
            if (static_cast<int>(in.a) < reg) {
                break;
            }
            std::optional<int> k;
            switch (in.op()) {
            case OpCode::LoadK:
            case OpCode::GetGlobal: k = static_cast<int>(in.bx); break;
            case OpCode::GetTable:
                if (in.c >= kMaxStack) {
                    k = in.c - kMaxStack;
                }
                break;
            default: break;
            }
            if (k && (!lowest || *k < *lowest)) {
                lowest = k;
            }
        }
        return lowest;
    }

    static Expr join(ExprKind kind, Expr left, Expr right, int ln)
    {
        // `x and true`, `x or false` and `x <op> nothing` are all just x.
        if (right.kind == ExprKind::None || (kind == ExprKind::And && right.kind == ExprKind::True) ||
            (kind == ExprKind::Or && right.kind == ExprKind::False)) {
            return left;
        }
        Expr e = Expr::make(kind);
        e.line = ln;
        e.kids.push_back(std::move(left));
        e.kids.push_back(std::move(right));
        return e;
    }

    void runOperands(int from, int to)
    {
        for (int p = from; p < to; ++p) {
            if (isTest(at(p).op()) && p + 1 < to && at(p + 1).op() == OpCode::Jmp) {
                p = parseValueLogic(p) - 1;
                continue;
            }
            if (step(p)) {
                fail("a statement inside an expression at pc " + std::to_string(p));
            }
        }
    }

    /// The outermost split of the units [first, last): the farthest later unit
    /// that a jump from inside the range lands on. Such a jump skips the rest
    /// of the left operand of an and/or, so the range reads as `left op right`
    /// with the split as the right operand's start. Returns `last` when the
    /// range is a plain chain; `whenTrue` tells whether the jumps into the
    /// split are taken on a true test (an `and`) or a false one (an `or`).
    size_t outerSplit(const std::vector<Unit>& units, size_t first, size_t last, bool& whenTrue) const
    {
        size_t split = last;
        for (size_t i = first; i < last; ++i) {
            for (size_t j = i + 1; j < last; ++j) {
                if (units[j].start == units[i].target && (split == last || j > split)) {
                    split = j;
                    whenTrue = jumpsWhenTrue(units[i]);
                }
            }
        }
        return split;
    }

    /// Runs the operand code of every unit of [first, last) and builds the
    /// condition they test: a jump to `trueTarget` means the whole condition
    /// is true, to `falseTarget` false. Falling off the last unit goes to
    /// `fallthrough`, one of the two targets. A jump to the start of a later
    /// unit splits the range into the two operands of an and/or.
    Expr parseUnits(const std::vector<Unit>& units, size_t first, size_t last, int trueTarget, int falseTarget,
                    int fallthrough)
    {
        if (first == last) {
            return Expr::make(fallthrough == trueTarget ? ExprKind::True : ExprKind::False);
        }
        bool whenTrue = false;
        const size_t split = outerSplit(units, first, last, whenTrue);
        if (split < last) {
            const int at = units[split].start;
            const int ln = line(units[split - 1].testPc >= 0 ? units[split - 1].testPc : units[split - 1].jmpPc);
            if (whenTrue) {
                // `left and right`: the left operand is true when it reaches the split.
                Expr left = parseUnits(units, first, split, at, falseTarget, at);
                Expr right = parseUnits(units, split, last, trueTarget, falseTarget, fallthrough);
                return join(ExprKind::And, std::move(left), std::move(right), ln);
            }
            // `left or right`: the left operand is false when it reaches the split.
            Expr left = parseUnits(units, first, split, trueTarget, at, at);
            Expr right = parseUnits(units, split, last, trueTarget, falseTarget, fallthrough);
            return join(ExprKind::Or, std::move(left), std::move(right), ln);
        }
        const Unit& u = units[first];
        runOperands(u.start, u.testPc);
        const int ln = line(u.testPc >= 0 ? u.testPc : u.jmpPc);
        if (means(u.target, trueTarget)) {
            Expr jump = unitCondition(u, true);
            return join(ExprKind::Or, std::move(jump),
                        parseUnits(units, first + 1, last, trueTarget, falseTarget, fallthrough), ln);
        }
        if (means(u.target, falseTarget)) {
            Expr pass = unitCondition(u, false);
            return join(ExprKind::And, std::move(pass),
                        parseUnits(units, first + 1, last, trueTarget, falseTarget, fallthrough), ln);
        }
        fail("a condition jumps into the middle of its operands at pc " + std::to_string(u.jmpPc));
    }

    /// Whether the jump of a unit is taken when its test holds: C of a TEST,
    /// A of a comparison.
    bool jumpsWhenTrue(const Unit& u) const
    {
        if (u.testPc < 0) {
            return true;
        }
        const Instruction& in = at(u.testPc);
        return in.op() == OpCode::Test ? in.c != 0 : in.a != 0;
    }

    /// An `if` whose condition is the given units. Appends the statement and
    /// returns the pc behind the whole statement.
    int parseIf(int pc, const std::vector<Unit>& units, int end, int loopExit, std::vector<Stmt>& out)
    {
        const size_t m = units.size();
        const int thenStart = units[m - 1].jmpPc + 1;
        const int target = units[m - 1].target;

        Stmt s;
        s.kind = StmtKind::If;
        s.line = line(pc);
        s.conds.push_back(parseUnits(units, 0, m, thenStart, target, thenStart));
        s.condLines.push_back(line(pc));
        expectNoPending(thenStart);

        // The then part runs statement by statement until it reaches the
        // place the false jumps mean. That may be a jump right behind the
        // statement which the false jumps were threaded through, or the jump
        // over an else part, whose target the false jumps then land behind.
        std::vector<Stmt> thenPart;
        int p = thenStart;
        int elseJump = -1;
        while (true) {
            if (isPlainJump(p) && means(target, p + 1) && !(loopExit >= 0 && means(jumpTarget(p), loopExit))) {
                elseJump = p;
                break;
            }
            if (means(target, p)) {
                break;
            }
            if (p >= end) {
                fail("the if at pc " + std::to_string(pc) + " ends outside its block");
            }
            const int next = parseStatement(p, end, loopExit, thenPart);
            if (next <= p) {
                fail("no progress at pc " + std::to_string(p));
            }
            p = next;
        }
        s.blocks.push_back(std::move(thenPart));
        if (elseJump < 0) {
            s.closeLines.push_back(0);
            out.push_back(std::move(s));
            return p;
        }
        s.closeLines.push_back(line(elseJump));

        // The else part runs from behind the jump to the place that jump means.
        const int elseTarget = jumpTarget(elseJump);
        std::vector<Stmt> elsePart;
        p = elseJump + 1;
        while (!means(elseTarget, p)) {
            if (p >= end) {
                fail("the else part at pc " + std::to_string(elseJump + 1) + " ends outside its block");
            }
            const int next = parseStatement(p, end, loopExit, elsePart);
            if (next <= p) {
                fail("no progress at pc " + std::to_string(p));
            }
            p = next;
        }
        if (elsePart.size() == 1 && elsePart[0].kind == StmtKind::If) {
            // `else if ... end end` and `elseif ... end` are the same code.
            Stmt& nested = elsePart[0];
            for (size_t i = 0; i < nested.conds.size(); ++i) {
                s.conds.push_back(std::move(nested.conds[i]));
                s.condLines.push_back(nested.condLines[i]);
            }
            for (std::vector<Stmt>& block : nested.blocks) {
                s.blocks.push_back(std::move(block));
            }
            for (const int closeLine : nested.closeLines) {
                s.closeLines.push_back(closeLine);
            }
            s.hasElse = nested.hasElse;
        } else {
            s.blocks.push_back(std::move(elsePart));
            s.closeLines.push_back(0);
            s.hasElse = true;
        }
        out.push_back(std::move(s));
        return p;
    }

    /// End of the `while` whose entry jump is at `pc`: the jump goes forward
    /// to the condition, and the condition jumps back to the body behind the
    /// entry. Returns the pc behind the loop, -1 when this is no `while`.
    int whileEnd(int pc, int end) const
    {
        const int cond = jumpTarget(pc);
        if (cond <= pc || cond > end) {
            return -1;
        }
        int last = -1;
        for (int p = cond; p < end; ++p) {
            if (at(p).op() == OpCode::Jmp && jumpTarget(p) == pc + 1) {
                last = p;
            }
        }
        return last >= 0 ? last + 1 : -1;
    }

    int parseWhile(int pc, int end, std::vector<Stmt>& out)
    {
        const int cond = jumpTarget(pc);
        const int loopEnd = whileEnd(pc, end);
        Stmt s;
        s.kind = StmtKind::While;
        s.line = line(pc);
        s.blocks.push_back(parseBlock(pc + 1, cond, loopEnd));
        std::vector<Unit> units = scanUnits(cond, loopEnd);
        if (units.empty() && cond + 1 == loopEnd && at(cond).op() == OpCode::Jmp) {
            Unit always;
            always.start = cond;
            always.testPc = -1;
            always.jmpPc = cond;
            always.target = jumpTarget(cond);
            units.push_back(always);
        }
        if (units.empty() || units.back().jmpPc + 1 != loopEnd) {
            fail("the condition of the while loop at pc " + std::to_string(pc) + " does not fill its code");
        }
        // The condition is coded after the body: true jumps back to the body,
        // false falls out of the loop.
        s.conds.push_back(parseUnits(units, 0, units.size(), pc + 1, loopEnd, loopEnd));
        s.condLines.push_back(line(cond));
        s.lastLine = line(loopEnd - 1);
        expectNoPending(loopEnd);
        out.push_back(std::move(s));
        return loopEnd;
    }

    /// The last jump of [pc, end) that goes back to `pc`, which closes a
    /// `repeat ... until` starting here; -1 when there is none.
    int repeatEnd(int pc, int end) const
    {
        int last = -1;
        for (int p = pc; p < end; ++p) {
            if (at(p).op() == OpCode::Jmp && jumpTarget(p) == pc) {
                last = p;
            }
        }
        return last;
    }

    int parseRepeat(int pc, int until, std::vector<Stmt>& out)
    {
        const int loopEnd = until + 1;
        Stmt s;
        s.kind = StmtKind::Repeat;
        s.line = line(pc);
        // The body runs up to the condition, which is the run of units that
        // ends with the jump at `until`; statements are read until it starts.
        std::vector<Stmt> body;
        int p = pc;
        std::vector<Unit> units;
        while (p < until) {
            units = scanUnits(p, loopEnd);
            if (!units.empty() && units.back().jmpPc == until) {
                break;
            }
            units.clear();
            const int next = parseStatement(p, until, loopEnd, body);
            if (next <= p) {
                fail("no progress at pc " + std::to_string(p));
            }
            p = next;
        }
        if (units.empty()) {
            if (p == until && at(until).op() == OpCode::Jmp) {
                Unit always;
                always.start = until;
                always.testPc = -1;
                always.jmpPc = until;
                always.target = pc;
                units.push_back(always);
            } else {
                fail("the condition of the repeat loop at pc " + std::to_string(pc) + " was not found");
            }
        }
        s.blocks.push_back(std::move(body));
        // False jumps back to the body, true falls out.
        s.conds.push_back(parseUnits(units, 0, units.size(), loopEnd, pc, loopEnd));
        s.condLines.push_back(line(units[0].start));
        s.lastLine = line(until);
        expectNoPending(loopEnd);
        out.push_back(std::move(s));
        return loopEnd;
    }

    // --- numeric for -------------------------------------------------------------

    /// The header of a numeric for that starts with the operand code at `pc`:
    /// the pc of its SUB A A A+2, which a jump to the FORLOOP follows, with
    /// the FORLOOP coming back to the instruction behind that jump. -1 when
    /// the statement is no for.
    int forHeaderFrom(int pc, int end) const
    {
        int p = pc;
        while (p < end && continuesStatement(p)) {
            const Instruction& in = at(p);
            if (in.op() == OpCode::Sub && in.a == in.b && in.c == in.a + 2 && p + 1 < end &&
                at(p + 1).op() == OpCode::Jmp) {
                const int target = jumpTarget(p + 1);
                if (target > p + 1 && target < size() && at(target).op() == OpCode::ForLoop && at(target).a == in.a &&
                    jumpTarget(target) == p + 2) {
                    return p;
                }
            }
            ++p;
        }
        return -1;
    }

    int parseFor(int pc, int header, std::vector<Stmt>& out)
    {
        runOperands(pc, header);
        const int base = at(header).a;
        const int forLoop = jumpTarget(header + 1);
        const int bodyStart = header + 2;
        Stmt s;
        s.kind = StmtKind::ForNum;
        s.line = line(forLoop); // the compiler files FORLOOP under the line of `for`
        s.lastLine = line(header);
        const std::optional<size_t> var = localAt(base, bodyStart);
        if (!var) {
            fail("the loop variable of the for at pc " + std::to_string(pc) + " is not in the debug information");
        }
        s.names.push_back(m_f.locals[*var].name);
        Expr init = takeRegister(base, header);
        Expr limit = takeRegister(base + 1, header);
        Expr stepValue = takeRegister(base + 2, header);
        s.values.push_back(std::move(init));
        s.values.push_back(std::move(limit));
        // The default step is a LOADK of 1, the same code an explicit 1 gives.
        if (!(stepValue.kind == ExprKind::Number && stepValue.number == 1.0)) {
            s.values.push_back(std::move(stepValue));
        }
        expectNoPending(header);
        s.blocks.push_back(parseBlock(bodyStart, forLoop, forLoop + 1));
        out.push_back(std::move(s));
        return forLoop + 1;
    }

    // --- and/or and comparisons as values ------------------------------------------

    /// A test met while a statement is still building its values: the units
    /// from `pc` compute a value with short circuits, possibly ending in the
    /// LOADBOOL pair that turns a comparison into true or false. Leaves the
    /// value in its register and returns the pc behind it.
    int parseValueLogic(int pc)
    {
        // The tests up to the end of the value; a test behind it belongs to
        // whatever the value is an operand of.
        const std::optional<int> valueEnd0 = valueLogicEnd(pc);
        if (!valueEnd0) {
            fail("no value logic at pc " + std::to_string(pc));
        }
        std::vector<Unit> units = scanUnits(pc, *valueEnd0, false);
        if (units.empty()) {
            fail("no value logic at pc " + std::to_string(pc));
        }
        int final = 0;
        for (const Unit& u : units) {
            final = std::max(final, u.target);
        }
        // The pair LOADBOOL reg 0 1 / LOADBOOL reg 1 0 sits right before the
        // farthest jump, or the farthest jump lands on one of the two.
        int trueLabel = -1;
        int falseLabel = -1;
        for (int q = final - 2; q <= final; ++q) {
            if (isLoadBool(q, 0, 1) && isLoadBool(q + 1, 1, 0) && at(q).a == at(q + 1).a) {
                falseLabel = q;
                trueLabel = q + 1;
                final = q + 2;
            }
        }
        // Only the units whose jumps stay inside this value belong to it.
        size_t count = 0;
        while (count < units.size() && units[count].jmpPc < final) {
            ++count;
        }
        units.resize(count);
        if (units.empty()) {
            fail("no value logic at pc " + std::to_string(pc));
        }
        // The operand code behind the last unit: up to the jump over the pair
        // (when the last operand is not a comparison) or up to `final`.
        int valueEnd = trueLabel >= 0 ? falseLabel : final;
        if (trueLabel >= 0 && valueEnd - 1 > units.back().jmpPc && at(valueEnd - 1).op() == OpCode::Jmp &&
            jumpTarget(valueEnd - 1) == final) {
            --valueEnd;
        }
        int dest = -1;
        if (trueLabel >= 0) {
            dest = at(trueLabel).a;
        } else if (valueEnd > units.back().jmpPc + 1) {
            dest = at(valueEnd - 1).a;
        } else {
            for (const Unit& u : units) {
                if (at(u.testPc).op() == OpCode::Test && u.target == final) {
                    dest = at(u.testPc).a;
                }
            }
        }
        if (dest < 0) {
            fail("the value logic at pc " + std::to_string(pc) + " has no destination register");
        }
        Expr value = parseValueUnits(units, 0, units.size(), final, final, trueLabel, falseLabel, valueEnd);
        setRegister(dest, std::move(value));
        m_valueDest = dest;
        return final;
    }

    /// The value of the units [first, last). A TEST whose jump leaves the
    /// whole value keeps its operand as the result (and/or by C); `trueTo`
    /// and `falseTo` are where a true or a false sub expression continues
    /// (the end of the value itself at the top), a comparison jumping to the
    /// true or false label becomes a boolean, and a jump to the start of a
    /// later operand splits the range into the two sides of an and/or. The
    /// operand behind the last unit runs up to `valueEnd`.
    Expr parseValueUnits(const std::vector<Unit>& units, size_t first, size_t last, int trueTo, int falseTo,
                         int trueLabel, int falseLabel, int valueEnd)
    {
        if (first == last) {
            const int start = units[last - 1].jmpPc + 1;
            if (start >= valueEnd) {
                return Expr::make(ExprKind::None); // the comparison itself is the value
            }
            runOperands(start, valueEnd);
            // Read before `valueEnd`: a local declared by the statement
            // starts owning the register right there.
            return takeRegister(at(valueEnd - 1).a, valueEnd - 1);
        }
        // The outermost split: the farthest later operand a jump lands on,
        // the last operand (behind the units) included.
        const int trailingStart = units[last - 1].jmpPc + 1;
        size_t split = last + 1;
        bool whenTrue = false;
        for (size_t i = first; i < last; ++i) {
            for (size_t j = i + 1; j <= last; ++j) {
                const int startOf = j < last ? units[j].start : trailingStart;
                if (j == last && trailingStart >= valueEnd) {
                    break; // no last operand of its own
                }
                if (units[i].target == startOf && (split > last || j > split)) {
                    split = j;
                    whenTrue = jumpsWhenTrue(units[i]);
                }
            }
        }
        if (split <= last) {
            const int at = split < last ? units[split].start : trailingStart;
            const int ln = line(units[split - 1].testPc);
            // `left and right` continues into the right side when true,
            // `left or right` when false.
            Expr left = whenTrue ? parseValueUnits(units, first, split, at, falseTo, trueLabel, falseLabel, at)
                                 : parseValueUnits(units, first, split, trueTo, at, trueLabel, falseLabel, at);
            Expr right = parseValueUnits(units, split, last, trueTo, falseTo, trueLabel, falseLabel, valueEnd);
            return join(whenTrue ? ExprKind::And : ExprKind::Or, std::move(left), std::move(right), ln);
        }
        const Unit& u = units[first];
        runOperands(u.start, u.testPc);
        const int ln = line(u.testPc);
        const Instruction& in = at(u.testPc);
        auto rest = [&]() {
            return parseValueUnits(units, first + 1, last, trueTo, falseTo, trueLabel, falseLabel, valueEnd);
        };
        // A jump to one of the LOADBOOLs makes the test a boolean, whether it
        // is a comparison or a TEST that a not turned into one.
        if (u.target == trueLabel) {
            Expr jump = unitCondition(u, true);
            return join(ExprKind::Or, std::move(jump), rest(), ln);
        }
        if (u.target == falseLabel) {
            Expr pass = unitCondition(u, false);
            return join(ExprKind::And, std::move(pass), rest(), ln);
        }
        if (in.op() == OpCode::Test) {
            // The operand itself is the result when the test holds.
            if (u.target == (in.c != 0 ? trueTo : falseTo)) {
                Expr operand = takeRegister(in.b, u.testPc);
                hintLine(operand, ln);
                return join(in.c != 0 ? ExprKind::Or : ExprKind::And, std::move(operand), rest(), ln);
            }
        } else if (jumpsWhenTrue(u) && u.target == trueTo) {
            Expr jump = unitCondition(u, true);
            return join(ExprKind::Or, std::move(jump), rest(), ln);
        } else if (!jumpsWhenTrue(u) && u.target == falseTo) {
            Expr pass = unitCondition(u, false);
            return join(ExprKind::And, std::move(pass), rest(), ln);
        }
        fail("a value jumps into the middle of its operands at pc " + std::to_string(u.jmpPc));
    }

    // --- emission -------------------------------------------------------------------

    std::string emit(const std::vector<Stmt>& body, int returnLine)
    {
        m_depth = 0;
        emitBlock(body, returnLine, body.empty() ? 0 : returnLine);
        return m_w.text();
    }

    void tok(const std::string& text, int ln = 0) { m_w.put(text, ln, m_depth); }

    /// Emits `e`. `hint` is the line its last token belongs on when the
    /// expression brings no line of its own.
    void emitExpr(const Expr& e, int hint)
    {
        const int last = e.line > 0 ? e.line : hint;
        switch (e.kind) {
        case ExprKind::Nil: tok("nil", last); break;
        case ExprKind::True: tok("true", last); break;
        case ExprKind::False: tok("false", last); break;
        case ExprKind::Number: tok(sourceNumberText(e.number), last); break;
        case ExprKind::String: tok(stringLiteral(e.text), last); break;
        case ExprKind::Global:
        case ExprKind::Local: tok(e.text, last); break;
        case ExprKind::Index: {
            const Expr& key = e.kids[1];
            emitOperand(e.kids[0], kPriorityAtom, 0);
            m_w.glue();
            if (key.kind == ExprKind::String && isIdentifier(key.text)) {
                tok(".");
                tok(key.text, last);
            } else {
                tok("[");
                emitExpr(key, 0);
                tok("]", last);
            }
            break;
        }
        case ExprKind::Call: {
            emitOperand(e.kids[0], kPriorityAtom, 0);
            m_w.glue();
            tok("(");
            for (size_t i = 1; i < e.kids.size(); ++i) {
                if (i > 1) {
                    tok(",");
                }
                emitValue(e.kids[i], i + 1 == e.kids.size(), 0);
            }
            tok(")", hint); // CALL is filed under `(`, so only the caller knows the line of `)`
            break;
        }
        case ExprKind::Binary: {
            // + - * / are left associative: the right operand binds one tighter.
            const int priority = priorityOf(e);
            emitOperand(e.kids[0], priority, 0);
            tok(e.text);
            emitOperand(e.kids[1], priority + 1, last);
            break;
        }
        case ExprKind::Compare:
            // Comparisons do not chain, so both sides need at least the next level.
            emitOperand(e.kids[0], kPriorityCompare + 1, 0);
            tok(e.text);
            emitOperand(e.kids[1], kPriorityCompare + 1, last);
            break;
        case ExprKind::Unary:
            tok("-");
            if (e.kids[0].kind != ExprKind::Unary) {
                m_w.glue(); // two minus signs in a row would open a comment
            }
            emitOperand(e.kids[0], kPriorityUnary, last);
            break;
        case ExprKind::Not:
            tok("not");
            emitOperand(e.kids[0], kPriorityUnary, last);
            break;
        case ExprKind::Concat:
            // One CONCAT instruction covers the whole run; a nested concatenation
            // came from a parenthesised one and has to stay apart.
            for (size_t i = 0; i < e.kids.size(); ++i) {
                if (i > 0) {
                    tok("..");
                }
                emitOperand(e.kids[i], kPriorityConcat + 1, i + 1 == e.kids.size() ? last : 0);
            }
            break;
        case ExprKind::Table:
            tok("{");
            for (size_t i = 0; i < e.kids.size(); ++i) {
                if (i > 0) {
                    tok(",");
                }
                emitValue(e.kids[i], i + 1 == e.kids.size(), 0);
            }
            tok("}", last);
            break;
        case ExprKind::And:
        case ExprKind::Or: {
            const int priority = priorityOf(e);
            emitOperand(e.kids[0], priority, 0);
            tok(e.kind == ExprKind::And ? "and" : "or");
            emitOperand(e.kids[1], priority + 1, hint);
            break;
        }
        case ExprKind::None: break;
        }
    }

    /// An operand that needs parentheses below `minPriority`.
    void emitOperand(const Expr& e, int minPriority, int hint)
    {
        if (priorityOf(e) < minPriority) {
            tok("(");
            emitExpr(e, 0);
            tok(")", hint);
        } else {
            emitExpr(e, hint);
        }
    }

    /// A value in a list. The last value of an argument list, a constructor
    /// or a return would hand on every result of a call, so a call that was
    /// cut down to one result there keeps the parentheses that cut it.
    void emitValue(const Expr& e, bool last, int hint)
    {
        if (last && e.kind == ExprKind::Call && !e.multret) {
            tok("(");
            emitExpr(e, 0);
            tok(")", hint);
        } else {
            emitExpr(e, hint);
        }
    }

    void emitList(const std::vector<Expr>& exprs, int lastHint, bool openLast = false)
    {
        for (size_t i = 0; i < exprs.size(); ++i) {
            if (i > 0) {
                tok(",");
            }
            const bool last = i + 1 == exprs.size();
            emitValue(exprs[i], openLast && last, last ? lastHint : 0);
        }
    }

    /// `nextLine` is the line whatever follows the block starts on, or -1.
    /// `closeAt` is the line of the instruction that consumed the last token
    /// of the block (the jump out of a then part, the final RETURN of the
    /// chunk) or 0: the text of the block has to reach that line, through
    /// the `end` of its last statement or, failing that, a `;`.
    void emitBlock(const std::vector<Stmt>& body, int nextLine, int closeAt = 0)
    {
        for (size_t i = 0; i < body.size(); ++i) {
            const bool last = i + 1 == body.size();
            const int follow = last ? (closeAt > 0 ? closeAt : nextLine) : body[i + 1].line;
            emitStatement(body[i], follow, last && closeAt > 0);
        }
        if (!body.empty() && closeAt > m_w.current()) {
            tok(";", closeAt);
        }
    }

    void emitNested(const std::vector<Stmt>& body, int nextLine, int closeAt = 0)
    {
        ++m_depth;
        emitBlock(body, nextLine, closeAt);
        --m_depth;
    }

    /// The line a closing keyword goes on: a line of its own when the next
    /// statement leaves room, else the end of the current line. An exact
    /// request puts it on `nextLine` itself whenever that is not behind the
    /// text already: the last `end` of the chunk gives the final RETURN its
    /// line.
    int closingLine(int nextLine, bool exact) const
    {
        const int current = m_w.current();
        if (nextLine < 0) {
            return current + 1;
        }
        if (exact) {
            return std::max(nextLine, current);
        }
        return nextLine > current + 1 ? current + 1 : current;
    }

    void emitStatement(const Stmt& s, int nextLine, bool exactClose)
    {
        switch (s.kind) {
        case StmtKind::Call:
            m_w.advance(s.line);
            emitExpr(s.values[0], 0);
            break;
        case StmtKind::Assign:
            m_w.advance(s.line);
            emitList(s.targets, 0);
            tok("=");
            emitList(s.values, s.lastLine);
            break;
        case StmtKind::Local:
            m_w.advance(s.line);
            tok("local");
            for (size_t i = 0; i < s.names.size(); ++i) {
                if (i > 0) {
                    tok(",");
                }
                tok(s.names[i]);
            }
            if (!s.values.empty()) {
                tok("=");
                emitList(s.values, s.lastLine);
            }
            break;
        case StmtKind::Return:
            tok("return", s.line);
            emitList(s.values, s.lastLine, true);
            break;
        case StmtKind::Break: tok("break", s.line); break;
        case StmtKind::If: {
            for (size_t i = 0; i < s.conds.size(); ++i) {
                tok(i == 0 ? "if" : "elseif", i == 0 ? s.line : s.condLines[i]);
                emitExpr(s.conds[i], 0);
                tok("then");
                emitNested(s.blocks[i], i + 1 < s.blocks.size() ? branchStart(s, i + 1) : nextLine,
                           i < s.closeLines.size() ? s.closeLines[i] : 0);
            }
            if (s.hasElse) {
                const std::vector<Stmt>& elsePart = s.blocks.back();
                const int follow = elsePart.empty() ? nextLine : elsePart[0].line;
                tok("else", closingLine(follow, false));
                emitNested(elsePart, nextLine);
            }
            tok("end", closingLine(nextLine, exactClose));
            break;
        }
        case StmtKind::While:
            tok("while", s.line);
            emitExpr(s.conds[0], 0);
            tok("do");
            emitNested(s.blocks[0], nextLine);
            tok("end", closingLine(nextLine, exactClose));
            break;
        case StmtKind::Repeat:
            tok("repeat", s.line);
            emitNested(s.blocks[0], s.condLines[0]);
            tok("until", s.condLines[0]);
            emitExpr(s.conds[0], s.lastLine);
            break;
        case StmtKind::ForNum:
            tok("for", s.line);
            tok(s.names[0]);
            tok("=");
            emitList(s.values, 0);
            tok("do");
            emitNested(s.blocks[0], nextLine);
            tok("end", closingLine(nextLine, exactClose));
            break;
        }
    }

    /// The line branch `i` of an `if` starts on: its condition, or for the
    /// else part its first statement (-1 when it is empty).
    static int branchStart(const Stmt& s, size_t i)
    {
        if (i < s.conds.size()) {
            return s.condLines[i];
        }
        const std::vector<Stmt>& elsePart = s.blocks[i];
        return elsePart.empty() ? -1 : elsePart[0].line;
    }

    const LuaFunction& m_f;
    std::vector<Instruction> m_code;
    std::vector<int> m_localReg;
    std::vector<Pending> m_reg;
    int m_valueDest = -1; // register the last value logic was stored into
    Writer m_w;
    int m_depth = 0;
};

} // namespace

Result<std::string> decompile(const LuaFunction& function)
{
    try {
        Decompiler d(function);
        return d.run();
    } catch (const DecompileError& e) {
        return Error(std::string("cannot decompile: ") + e.what());
    }
}

Result<std::string> decompile(const LuaChunk& chunk)
{
    return decompile(chunk.main);
}

} // namespace th::script
