#pragma once

#include <th/container/list.hpp>
#include <th/core/types.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace th::container {

/// What a byte range most likely holds. Decided by heuristics, so the
/// classification is a hint for humans and for the viewers — never a fact.
enum class NodeKind
{
    List,       // a list (type byte + entries)
    Record,     // 4 flag bytes + list
    String,     // int32 length + printable ASCII
    Int32,      // exactly 4 bytes
    FloatArray, // multiple of 4 bytes, 8..64 bytes, plausible floats
    Raw         // anything else
};

[[nodiscard]] const char* nodeKindName(NodeKind kind);

/// Node of the structure tree built by `buildTree`.
struct Node
{
    NodeKind kind = NodeKind::Raw;
    u32 id = 0;                   // entry id in the parent list (0 for the root)
    Span span;                    // bytes of the node including its own header
    std::optional<Record> record; // set for Record nodes
    std::optional<List> list;     // set for List nodes (also the list part of a Record)
    std::string preview;          // short human readable summary
    std::vector<Node> children;
    bool truncated = false; // children were cut by the limits

    [[nodiscard]] u64 size() const { return span.size(); }
};

struct TreeLimits
{
    int maxDepth = 8;
    size_t maxChildren = 64;   // per node
    size_t maxNodes = 200'000; // total safety bound
};

/// Explores `span` recursively: tries list, then record, then leaf heuristics.
[[nodiscard]] Node buildTree(ByteSpan file, Span span, const TreeLimits& limits = {});

/// Classifies a single byte range without recursing.
[[nodiscard]] NodeKind classifyLeaf(ByteSpan file, Span span);

/// Text rendering of a tree (one line per node, indented).
[[nodiscard]] std::string renderTree(const Node& root, ByteSpan file, int maxDepth = 8);

} // namespace th::container
