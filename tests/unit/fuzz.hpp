#pragma once

#include <th/core/types.hpp>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// A mutation fuzzer for the parsers: every seed file is cut short, has bytes
// overwritten, has the values that look like lengths or counts replaced and
// has blocks exchanged, each with a fixed random seed so a run is repeatable.
// An input fails when anything escapes the parser as an exception, when it
// runs past the time limit or when a single allocation exceeds what the size
// of the input can justify.
namespace th::fuzz {

/// Inputs made from each seed, per kind of mutation.
struct Plan
{
    size_t truncations = 0; // the seed cut at offsets spread over its length
    size_t corruptions = 0; // one to eight bytes overwritten
    size_t lengths = 0;     // a 32 bit value that could be a length or a count replaced
    size_t swaps = 0;       // two blocks of the seed exchanged

    [[nodiscard]] size_t perSeed() const { return truncations + corruptions + lengths + swaps; }
};

struct Seed
{
    std::string name;
    Bytes bytes;
};

/// A parser entry point and the calls a caller makes on what it returns.
struct Target
{
    std::string name;
    std::function<void(ByteSpan)> run;
};

struct Failure
{
    std::string input; // target, seed and mutation
    std::string what;
    std::filesystem::path saved; // the input as a file, to reproduce it with
};

struct Report
{
    size_t inputs = 0;
    std::vector<Failure> failures;
    double seconds = 0.0;
    double slowest = 0.0;
    std::string slowestInput;
};

/// Calls `visit` with every mutation of `seed` the plan asks for, in a fixed
/// order; the second argument names the mutation ("cut at 120").
void forEachMutation(const Bytes& seed, const Plan& plan, u64 rngSeed,
                     const std::function<void(const Bytes&, const std::string&)>& visit);

/// The largest single allocation an input of `size` bytes may make.
[[nodiscard]] u64 allocationLimit(u64 size);

/// Runs `target` over each seed as it is and over its mutations.
[[nodiscard]] Report run(const Target& target, const std::vector<Seed>& seeds, const Plan& plan, u64 rngSeed);

/// Runs one input under the same checks; an empty string when it passes.
[[nodiscard]] std::string runOne(const Target& target, ByteSpan input);

/// Seconds one input may take before it counts as a hang.
inline constexpr double kInputSeconds = 2.0;

/// Seconds after which a hung input stops the whole process, since a loop
/// that never ends cannot be interrupted from inside.
inline constexpr double kHangSeconds = 60.0;

} // namespace th::fuzz
