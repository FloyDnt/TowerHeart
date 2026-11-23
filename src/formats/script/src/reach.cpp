#include <th/script/reach.hpp>

#include <algorithm>
#include <string>
#include <unordered_map>

namespace th::script {

namespace {

/// A value a test compares, where it is known.
struct Known
{
    ArgKind kind = ArgKind::Nil;
    f64 number = 0.0;
    std::string text;
    bool boolean = false;
};

std::optional<Known> knownValue(const CallArgument& argument, const CallValue& value)
{
    if (argument.kind == ArgKind::Dynamic) {
        const std::optional<CallArgument> answer = value ? value(argument) : std::nullopt;
        if (!answer || answer->kind == ArgKind::Dynamic) {
            return std::nullopt;
        }
        return Known{answer->kind, answer->number, answer->text, answer->boolean};
    }
    return Known{argument.kind, argument.number, argument.text, argument.boolean};
}

/// Lua: nil and false are false, every other value true.
bool truthy(const Known& known)
{
    return known.kind == ArgKind::Boolean ? known.boolean : known.kind != ArgKind::Nil;
}

/// What the test of an EQ, LT or LE gives, where its operands are known.
std::optional<bool> compared(const Branch& branch, const Known& left, const Known& right)
{
    if (branch.op == OpCode::Eq) {
        if (left.kind != right.kind) {
            return false;
        }
        switch (left.kind) {
        case ArgKind::Number: return left.number == right.number;
        case ArgKind::String: return left.text == right.text;
        case ArgKind::Boolean: return left.boolean == right.boolean;
        default: return true; // nil and nil
        }
    }
    if (left.kind != ArgKind::Number || right.kind != ArgKind::Number) {
        return std::nullopt;
    }
    return branch.op == OpCode::Lt ? left.number < right.number : left.number <= right.number;
}

/// Whether the test skips the jump behind it: EQ, LT and LE skip it when their
/// result is not A, TEST when the falseness of its register is C. None where
/// the operands are not known.
std::optional<bool> skips(const Branch& branch, const CallValue& value)
{
    const std::optional<Known> left = knownValue(branch.left, value);
    if (!left) {
        return std::nullopt;
    }
    if (branch.op == OpCode::Test) {
        return (truthy(*left) ? 0 : 1) == branch.expect;
    }
    const std::optional<Known> right = knownValue(branch.right, value);
    const std::optional<bool> result = right ? compared(branch, *left, *right) : std::nullopt;
    if (!result) {
        return std::nullopt;
    }
    return (*result ? 1 : 0) != branch.expect;
}

/// The instructions each one may pass to; code.size() stands for the end.
class Paths
{
public:
    Paths(const LuaFunction& function, const std::vector<Branch>& branches, const CallValue& value)
        : m_size(static_cast<u32>(function.code.size())), m_next(function.code.size())
    {
        std::unordered_map<u32, std::optional<bool>> decided;
        for (const Branch& branch : branches) {
            decided[branch.pc] = skips(branch, value);
        }
        for (u32 pc = 0; pc < m_size; ++pc) {
            const auto found = decided.find(pc);
            const Instruction in = decodeInstruction(function.code[pc]);
            m_next[pc] = successors(in, pc, closureUpvalues(function, in),
                                    found != decided.end() ? found->second : std::nullopt);
        }
    }

    /// Whether a path from the start reaches `target`, passing by `avoid`
    /// (the size of the code for none).
    [[nodiscard]] bool reaches(u32 target, u32 avoid) const { return walk({0}, avoid)[target]; }

    /// The instructions a path that leaves `from` reaches, `from` itself only
    /// where a path comes back to it.
    [[nodiscard]] std::vector<bool> after(u32 from) const { return walk(m_next[from], m_size); }

    /// Every instruction a path from `starts` reaches without going on past
    /// `avoid`; the starts count as reached.
    [[nodiscard]] std::vector<bool> walk(std::vector<u32> open, u32 avoid) const
    {
        std::vector<bool> seen(m_size + 1, false);
        for (const u32 pc : open) {
            seen[pc] = true;
        }
        while (!open.empty()) {
            const u32 pc = open.back();
            open.pop_back();
            if (pc == m_size || pc == avoid) {
                continue;
            }
            for (const u32 next : m_next[pc]) {
                if (!seen[next]) {
                    seen[next] = true;
                    open.push_back(next);
                }
            }
        }
        return seen;
    }

    /// Whether an end is reached from the start without passing `avoid`.
    [[nodiscard]] bool endsWithout(u32 avoid) const
    {
        for (u32 pc = 0; pc <= m_size; ++pc) {
            if (isEnd(pc) && pc != avoid && reaches(pc, avoid)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] u32 size() const { return m_size; }

private:
    [[nodiscard]] bool isEnd(u32 pc) const { return pc == m_size || m_next[pc].empty(); }

    /// TFORPREP jumps to the TFORLOOP that tests the loop; a CLOSURE steps over
    /// the instructions that name its upvalues.
    [[nodiscard]] std::vector<u32> successors(const Instruction& in, u32 pc, u32 upvalues,
                                              std::optional<bool> skip) const
    {
        const auto at = [this](i64 to) { return static_cast<u32>(std::clamp<i64>(to, 0, m_size)); };
        if (!in.known()) {
            return {at(pc + 1)};
        }
        switch (in.op()) {
        case OpCode::Return: return {};
        case OpCode::Jmp:
        case OpCode::TForPrep: return {at(pc + 1 + static_cast<i64>(in.sbx))};
        case OpCode::Closure: return {at(pc + 1 + static_cast<i64>(upvalues))};
        case OpCode::ForLoop: return {at(pc + 1 + static_cast<i64>(in.sbx)), at(pc + 1)};
        case OpCode::TForLoop: return {at(pc + 1), at(pc + 2)};
        case OpCode::LoadBool: return {at(in.c != 0 ? pc + 2 : pc + 1)};
        case OpCode::Eq:
        case OpCode::Lt:
        case OpCode::Le:
        case OpCode::Test:
            if (skip) {
                return {at(*skip ? pc + 2 : pc + 1)};
            }
            return {at(pc + 1), at(pc + 2)};
        default: return {at(pc + 1)};
        }
    }

    u32 m_size = 0;
    std::vector<std::vector<u32>> m_next;
};

} // namespace

std::vector<Reach> reachOf(const LuaFunction& function, const std::vector<Branch>& branches,
                           const std::vector<u32>& pcs, const CallValue& value)
{
    const Paths paths(function, branches, value);
    std::vector<Reach> out;
    out.reserve(pcs.size());
    for (const u32 pc : pcs) {
        if (pc >= paths.size() || !paths.reaches(pc, paths.size())) {
            out.push_back(Reach::Never);
        } else {
            out.push_back(paths.endsWithout(pc) ? Reach::Maybe : Reach::Always);
        }
    }
    return out;
}

std::vector<bool> writtenBefore(const LuaFunction& function, const std::vector<Branch>& branches,
                                const std::vector<u32>& reads, const std::vector<u32>& writes)
{
    const Paths paths(function, branches, CallValue{});
    std::vector<bool> out(reads.size(), false);
    for (const u32 write : writes) {
        if (write >= paths.size() || !paths.reaches(write, paths.size())) {
            continue;
        }
        const std::vector<bool> later = paths.after(write);
        for (size_t i = 0; i < reads.size(); ++i) {
            out[i] = out[i] || (reads[i] < later.size() && later[reads[i]]);
        }
    }
    return out;
}

} // namespace th::script
