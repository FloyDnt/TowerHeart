#pragma once

// Light samples of the installation for the [game] cases whose full census
// runs as a [.sweep] case: a few assets of every group, spread over the files
// that hold them rather than taken off the front of the catalog, so the plain
// run keeps the checks of the census at a fraction of its time.

#include <th/project/catalog.hpp>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace thtest {

using AssetFilter = std::function<bool(const th::project::AssetEntry&)>;
using AssetGroup = std::function<std::string(const th::project::AssetEntry&)>;

/// Up to `perGroup` assets of every group `groupOf` names among those `accept`
/// lets through: the first asset of every file of the group, then the second
/// of every file, and so on. The catalog order fixes the pick, so a count taken
/// over the sample stays the same from run to run.
inline std::vector<th::AssetRef> spreadSample(const th::project::Catalog& catalog, const AssetFilter& accept,
                                              const AssetGroup& groupOf, size_t perGroup)
{
    std::map<std::string, std::map<std::string, std::vector<const th::project::AssetEntry*>>> byGroup;
    for (const th::project::AssetEntry& entry : catalog.assets()) {
        if (accept(entry)) {
            byGroup[groupOf(entry)][entry.file.generic_string()].push_back(&entry);
        }
    }
    std::vector<th::AssetRef> out;
    for (const auto& [group, byFile] : byGroup) {
        size_t taken = 0;
        for (size_t round = 0; taken < perGroup; ++round) {
            bool any = false;
            for (const auto& [file, entries] : byFile) {
                if (round < entries.size() && taken < perGroup) {
                    out.push_back(catalog.refOf(*entries[round]));
                    ++taken;
                    any = true;
                }
            }
            if (!any) {
                break;
            }
        }
    }
    return out;
}

/// The class of a pack record, or "file" for a loose file of the same kind.
inline std::string classOf(const th::project::AssetEntry& entry)
{
    if (entry.chunk.empty()) {
        return "file";
    }
    std::string text;
    for (const th::u8 byte : entry.flag) {
        text += (text.empty() ? "" : ",") + std::to_string(byte);
    }
    return text;
}

} // namespace thtest
