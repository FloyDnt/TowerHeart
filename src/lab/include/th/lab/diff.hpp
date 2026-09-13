#pragma once

#include <th/container/list.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
#include <vector>

namespace th::lab {

/// One record to compare, and the label the report calls it by.
struct RecordView
{
    ByteSpan file;
    Span span;
    std::string label;
};

enum class DiffState
{
    OnlyA,
    OnlyB,
    Same,
    Different
};

[[nodiscard]] const char* diffStateName(DiffState state);

struct FieldDiff
{
    u32 id = 0;
    DiffState state = DiffState::Same;
    u64 sizeA = 0;
    u64 sizeB = 0;
    u64 firstDifference = 0; // offset inside the field, set when the state is Different
    bool sizeDiffers = false;
};

struct RecordDiff
{
    std::string labelA;
    std::string labelB;
    std::string flagA;
    std::string flagB;
    bool flagsDiffer = false;
    std::vector<FieldDiff> fields; // ascending id
    size_t same = 0;
    size_t different = 0;
    size_t onlyA = 0;
    size_t onlyB = 0;
};

/// Compares the fields of two records by id. A field present on both sides is
/// equal when its bytes are; otherwise the offset of the first byte that
/// differs is reported, counted from the start of the field. Two fields of
/// different lengths differ at the first byte past the shorter one when the
/// shared prefix is equal.
[[nodiscard]] Result<RecordDiff> recordDiff(const RecordView& a, const RecordView& b);

} // namespace th::lab
