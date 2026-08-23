#include <th/container/tree.hpp>
#include <th/core/strings.hpp>

#include <cmath>
#include <cstring>
#include <sstream>

namespace th::container {

namespace {

struct Builder
{
    ByteSpan file;
    TreeLimits limits;
    size_t nodes = 0;

    [[nodiscard]] ByteSpan slice(Span span) const
    {
        const u64 end = std::min<u64>(span.end, file.size());
        const u64 begin = std::min<u64>(span.offset, end);
        return file.subspan(static_cast<size_t>(begin), static_cast<size_t>(end - begin));
    }

    static bool plausibleFloat(f32 v)
    {
        if (std::isnan(v) || std::isinf(v)) {
            return false;
        }
        const f32 a = std::fabs(v);
        return a == 0.0f || (a > 1e-6f && a < 1e7f);
    }

    std::string leafPreview(Span span, NodeKind kind) const
    {
        ByteSpan bytes = slice(span);
        switch (kind) {
        case NodeKind::String: {
            ByteReader r(bytes);
            return "\"" + r.lengthString() + "\"";
        }
        case NodeKind::Int32: {
            i32 iv;
            f32 fv;
            std::memcpy(&iv, bytes.data(), 4);
            std::memcpy(&fv, bytes.data(), 4);
            std::ostringstream out;
            out << "i32=" << iv << " f32=" << fv;
            return out.str();
        }
        case NodeKind::FloatArray: {
            std::ostringstream out;
            out << "f32[";
            const size_t count = bytes.size() / 4;
            for (size_t i = 0; i < count; ++i) {
                f32 v;
                std::memcpy(&v, bytes.data() + i * 4, 4);
                out << (i ? ", " : "") << v;
            }
            out << "]";
            return out.str();
        }
        default:
            return "raw[" + std::to_string(bytes.size()) + "] " + str::hex(bytes, 16) + "  " +
                   str::printable(bytes, 16);
        }
    }

    Node leaf(u32 id, Span span) const
    {
        Node node;
        node.id = id;
        node.span = span;
        node.kind = classifyLeaf(file, span);
        node.preview = leafPreview(span, node.kind);
        return node;
    }

    Node build(u32 id, Span span, int depth)
    {
        ++nodes;
        if (span.size() < 1 || span.offset >= file.size()) {
            return leaf(id, span);
        }

        std::optional<Record> record;
        std::optional<List> list = parseList(file, span);
        if (list && list->empty()) {
            list.reset();
        }
        if (!list && span.size() > 5) {
            record = parseRecord(file, span);
            if (record && record->list.empty()) {
                record.reset();
            }
        }
        if (!list && !record) {
            return leaf(id, span);
        }

        Node node;
        node.id = id;
        node.span = span;
        if (record) {
            node.kind = NodeKind::Record;
            node.record = std::move(*record);
        } else {
            node.kind = NodeKind::List;
            node.list = std::move(*list);
        }
        const List& inner = node.record ? node.record->list : *node.list;
        {
            std::ostringstream out;
            out << (node.record ? "record " + node.record->flagText() : std::string("list"))
                << " type=" << int(inner.type) << " entries=" << inner.size() << " [";
            size_t shown = 0;
            for (const Entry& e : inner.entries) {
                if (shown++ == 24) {
                    out << ", ...";
                    break;
                }
                out << (shown > 1 ? "," : "") << e.id;
            }
            out << "]";
            node.preview = out.str();
        }

        if (depth >= limits.maxDepth || nodes >= limits.maxNodes) {
            node.truncated = !inner.empty();
            return node;
        }
        size_t count = 0;
        for (const Entry& e : inner.entries) {
            if (count++ >= limits.maxChildren || nodes >= limits.maxNodes) {
                node.truncated = true;
                break;
            }
            node.children.push_back(build(e.id, e.data, depth + 1));
        }
        return node;
    }
};

void render(const Node& node, ByteSpan file, int depth, int maxDepth, std::string& out)
{
    out.append(static_cast<size_t>(depth) * 2, ' ');
    out += "[" + std::to_string(node.id) + "] @" + std::to_string(node.span.offset) + " +" +
           std::to_string(node.span.size()) + "  " + node.preview + "\n";
    if (depth >= maxDepth) {
        return;
    }
    for (const Node& child : node.children) {
        render(child, file, depth + 1, maxDepth, out);
    }
    if (node.truncated) {
        out.append(static_cast<size_t>(depth + 1) * 2, ' ');
        out += "...\n";
    }
}

} // namespace

const char* nodeKindName(NodeKind kind)
{
    switch (kind) {
    case NodeKind::List: return "list";
    case NodeKind::Record: return "record";
    case NodeKind::String: return "string";
    case NodeKind::Int32: return "int32";
    case NodeKind::FloatArray: return "floats";
    case NodeKind::Raw: return "raw";
    }
    return "?";
}

NodeKind classifyLeaf(ByteSpan file, Span span)
{
    const u64 end = std::min<u64>(span.end, file.size());
    if (span.offset >= end) {
        return NodeKind::Raw;
    }
    ByteSpan bytes = file.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(end - span.offset));
    const size_t size = bytes.size();

    if (size >= 5) {
        i32 length;
        std::memcpy(&length, bytes.data(), 4);
        if (length >= 0 && static_cast<size_t>(length) + 4 == size) {
            ByteSpan text = bytes.subspan(4);
            // allow a trailing NUL inside the counted bytes
            size_t n = text.size();
            while (n > 0 && text[n - 1] == 0) {
                --n;
            }
            if (n > 0 && str::isPrintableAscii(text.subspan(0, n))) {
                return NodeKind::String;
            }
        }
    }
    if (size == 4) {
        return NodeKind::Int32;
    }
    if (size % 4 == 0 && size >= 8 && size <= 64) {
        bool ok = true;
        for (size_t i = 0; i < size && ok; i += 4) {
            f32 v;
            std::memcpy(&v, bytes.data() + i, 4);
            ok = Builder::plausibleFloat(v);
        }
        if (ok) {
            return NodeKind::FloatArray;
        }
    }
    return NodeKind::Raw;
}

Node buildTree(ByteSpan file, Span span, const TreeLimits& limits)
{
    Builder builder{file, limits, 0};
    return builder.build(0, span, 0);
}

std::string renderTree(const Node& root, ByteSpan file, int maxDepth)
{
    std::string out;
    render(root, file, 0, maxDepth, out);
    return out;
}

} // namespace th::container
