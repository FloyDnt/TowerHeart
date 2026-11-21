#pragma once

#include <th/core/types.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>

#include <functional>
#include <optional>
#include <vector>

// Which instructions of a function run, read off its byte code alone: a test
// whose operands are constants, or calls whose answer is given (the number
// GetMetaInt("Buy_Spire") reads from a profile), takes one way; every other
// test takes both. No script is run.
namespace th::script {

/// Whether an instruction runs when its function does.
enum class Reach : u8
{
    Never,  // no path the decided tests leave reaches it
    Maybe,  // a path reaches it and another passes it by
    Always, // every path from the start to an end passes it
};

/// The number a call answers where it is known: a Dynamic argument of origin
/// CALL with its call and key (CallArgument::call, key). None for the rest.
using CallValue = std::function<std::optional<f64>(const CallArgument& argument)>;

/// The reach of the instructions at `pcs` of `function`, in their order. The
/// tests are `branches` (callFlow of the same function); EQ compares two known
/// values of any kind, LT and LE two numbers, TEST one known value. A path ends
/// at a RETURN or past the last instruction.
[[nodiscard]] std::vector<Reach> reachOf(const LuaFunction& function, const std::vector<Branch>& branches,
                                         const std::vector<u32>& pcs, const CallValue& value);

} // namespace th::script
