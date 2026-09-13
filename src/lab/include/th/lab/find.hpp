#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// What to look for in a byte range.
struct FindQuery
{
    enum class Mode
    {
        F32Range,   // a four byte float inside [low, high]
        I32Equal,   // a four byte signed integer equal to `value`
        ByteString, // a literal byte pattern
        Text        // an ASCII string
    };

    Mode mode = Mode::F32Range;
    f32 low = 0.0f;
    f32 high = 0.0f;
    i32 value = 0;
    Bytes pattern;
    std::string text;
    bool caseSensitive = true;
    bool alignedOnly = false; // numbers only where the offset is a multiple of four
    /// Walk the list tree of the range and look only inside its leaf fields;
    /// a number then has to be a field of exactly four bytes. Without it every
    /// byte offset of the range is tried, blobs included.
    bool fieldsOnly = false;
    int maxDepth = 12;  // list levels the field walk descends
    size_t context = 8; // bytes kept before and after a hit
    size_t maxHits = 0; // 0 = every hit
};

struct FindHit
{
    u64 offset = 0;
    u32 fieldId = 0;       // id of the field the hit sits in, with the field walk
    u64 fieldSize = 0;     // size of that field
    std::string fieldPath; // ids from the root of the range down to it, "20/36"
    i32 asI32 = 0;
    f32 asF32 = 0.0f;
    std::string text; // the matched string, for the string searches
    Bytes before;     // context bytes before the hit
    Bytes match;      // the matched bytes
    Bytes after;      // context bytes after the hit
};

struct FindResult
{
    Span span;
    size_t total = 0; // hits found, also when the list below was cut short
    bool truncated = false;
    std::vector<FindHit> hits;
    /// Hits per field path, filled by the field walk. Tells apart a value that
    /// sits in one named field from one buried in a blob of many.
    std::map<std::string, size_t> perPath;
};

/// Scans [span.offset, span.end) of `file`. Offsets are absolute; alignment is
/// counted from the start of the range, so a record scanned on its own aligns
/// the same way it does inside its file. With `fieldsOnly` the range has to
/// start at a list or a record.
[[nodiscard]] Result<FindResult> findValues(ByteSpan file, Span span, const FindQuery& query);

/// "16", "16:16", "0.0001:1000" -> a float range. Fails on anything else.
[[nodiscard]] bool parseFloatRange(std::string_view text, f32& low, f32& high);

/// "4f4e" or "4f 4e" -> the bytes. Fails on an odd digit count or a non digit.
[[nodiscard]] bool parseHexBytes(std::string_view text, Bytes& out);

} // namespace th::lab
