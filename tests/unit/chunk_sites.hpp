#pragma once

// Where a Lua chunk of a list based file sits, found the way a census finds
// it: by the signature of the chunk in the bytes of the file, then down the
// lists from the top to the field 23 that holds it.

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/core/types.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace th::test {

/// The files of the installation with one of the extensions, sorted.
inline std::vector<std::filesystem::path> filesWith(const std::filesystem::path& root,
                                                    const std::vector<std::string>& exts)
{
    std::vector<std::filesystem::path> out;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() &&
            std::find(exts.begin(), exts.end(), file::extension(entry.path())) != exts.end()) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// The list an entry holds, or the list of the record it holds.
inline std::optional<container::List> innerList(ByteSpan file, const container::Entry& entry)
{
    if (std::optional<container::List> list = container::parseList(file, entry); list && !list->empty()) {
        return list;
    }
    if (entry.size() > 5) {
        if (std::optional<container::Record> record = container::parseRecord(file, entry);
            record && !record->list.empty()) {
            return record->list;
        }
    }
    return std::nullopt;
}

/// Where one chunk sits: the field ids from the top list down to field 23,
/// and the block that holds it.
struct ChunkSite
{
    std::vector<u32> path; // the top item first, 23 last
    container::List block;
    bool found = false;
};

inline ChunkSite siteOf(ByteSpan file, const container::List& top, u64 offset)
{
    ChunkSite site;
    container::List list = top;
    for (int depth = 0; depth < 24; ++depth) {
        const auto at = std::find_if(list.entries.begin(), list.entries.end(),
                                     [&](const container::Entry& e) { return e.data.contains(offset); });
        if (at == list.entries.end()) {
            return site;
        }
        site.path.push_back(at->id);
        if (at->offset() == offset) {
            site.block = list;
            site.found = true;
            return site;
        }
        std::optional<container::List> next = innerList(file, *at);
        if (!next) {
            return site;
        }
        list = std::move(*next);
    }
    return site;
}

/// The place a census counts a chunk under, read off its path.
inline std::string placeOf(container::FileKind kind, const std::vector<u32>& path)
{
    if (kind == container::FileKind::MapFile) {
        const u32 item = path.front();
        if (item == 25 || item == 33 || item == 36 || item == 127 || item == 120) {
            return "map " + std::to_string(item);
        }
        return "map other";
    }
    if (kind == container::FileKind::BareList) {
        return "quest file";
    }
    if (path.size() >= 2 && path[0] == 70) {
        return "pack 70/" + std::to_string(path[1]);
    }
    return "pack template";
}

} // namespace th::test
