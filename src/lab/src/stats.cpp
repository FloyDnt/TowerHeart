#include "walk.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/stats.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace th::lab {

namespace {

bool plausibleFloat(f32 value)
{
    if (std::isnan(value) || std::isinf(value)) {
        return false;
    }
    const f32 magnitude = std::fabs(value);
    return magnitude == 0.0f || (magnitude > 1e-6f && magnitude < 1e7f);
}

/// The kind the structure tree would give the range. A four byte field always
/// holds a number in this format, so it is never tried as a list first.
container::NodeKind kindOf(ByteSpan file, Span span)
{
    if (span.size() != 4) {
        std::optional<container::List> list = container::parseList(file, span);
        if (list && !list->empty()) {
            return container::NodeKind::List;
        }
        if (span.size() > 5) {
            std::optional<container::Record> record = container::parseRecord(file, span);
            if (record && !record->list.empty()) {
                return container::NodeKind::Record;
            }
        }
    }
    return container::classifyLeaf(file, span);
}

template <typename K>
std::vector<std::pair<K, size_t>> topOf(const std::map<K, size_t>& counts, size_t limit)
{
    std::vector<std::pair<K, size_t>> out(counts.begin(), counts.end());
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

} // namespace

StatsCollector::StatsCollector(std::vector<u32> path) : m_path(std::move(path)) {}

void StatsCollector::addRecord(ByteSpan file, Span span)
{
    std::optional<container::Record> record = container::parseRecord(file, span);
    if (!record) {
        return;
    }
    ++m_records;
    if (!m_haveFlag) {
        m_flag = record->flag;
        m_haveFlag = true;
    }

    container::List list = std::move(record->list);
    for (u32 id : m_path) {
        const container::Entry* entry = list.find(id);
        if (!entry) {
            return;
        }
        std::optional<container::List> nested = container::parseList(file, *entry);
        if (!nested) {
            return;
        }
        list = std::move(*nested);
    }
    addList(file, list);
}

void StatsCollector::addRecord(ByteSpan file, const std::array<u8, 4>& flag, const container::List& list)
{
    ++m_records;
    if (!m_haveFlag) {
        m_flag = flag;
        m_haveFlag = true;
    }
    addList(file, list);
}

void StatsCollector::addList(ByteSpan file, const container::List& list)
{
    ++m_surveyed;
    for (const container::Entry& entry : list.entries) {
        Field& field = m_fields[entry.id];
        ++field.present;
        const u64 size = entry.size();
        ++field.sizes[size];

        const container::NodeKind kind = kindOf(file, entry.data);
        ++field.kinds[kind];

        if (size == 1 && entry.offset() < file.size()) {
            ++field.byteValues[file[static_cast<size_t>(entry.offset())]];
        }
        if (size == 4 && entry.offset() + 4 <= file.size()) {
            u32 bits = 0;
            std::memcpy(&bits, file.data() + entry.offset(), 4);
            ++field.words[bits];
        }
        switch (kind) {
        case container::NodeKind::List:
        case container::NodeKind::Record: {
            std::optional<container::List> nested;
            if (kind == container::NodeKind::Record) {
                std::optional<container::Record> inner = container::parseRecord(file, entry);
                if (inner) {
                    nested = std::move(inner->list);
                }
            } else {
                nested = container::parseList(file, entry);
            }
            if (nested) {
                const size_t count = nested->size();
                field.minElements = field.lists ? std::min(field.minElements, count) : count;
                field.maxElements = field.lists ? std::max(field.maxElements, count) : count;
                ++field.lists;
            }
            break;
        }
        case container::NodeKind::String: ++field.strings[container::readLengthString(file, entry)]; break;
        case container::NodeKind::Raw:
            ++field.raw;
            ++field.rawSizes[size];
            break;
        default: break;
        }
    }
}

ClassStats StatsCollector::build() const
{
    ClassStats stats;
    stats.flag = m_flag;
    stats.flagText = container::Record{m_flag, {}}.flagText();
    stats.path = m_path;
    stats.walk = m_walk;
    for (const u32 id : m_path) {
        if (!stats.pathText.empty()) {
            stats.pathText += '/';
        }
        stats.pathText += std::to_string(id);
    }
    stats.records = m_records;
    stats.surveyed = m_surveyed;
    stats.files = m_files;

    for (const auto& [id, field] : m_fields) {
        FieldStats out;
        out.id = id;
        out.present = field.present;
        out.share = m_surveyed ? static_cast<double>(field.present) / static_cast<double>(m_surveyed) : 0.0;
        if (!field.sizes.empty()) {
            out.minSize = field.sizes.begin()->first;
            out.maxSize = field.sizes.rbegin()->first;
            out.commonSizes = topOf(field.sizes, kTopSizes);
        }
        out.kinds = topOf(field.kinds, field.kinds.size());

        for (const auto& entry : field.byteValues) {
            out.bytes += entry.second;
        }
        out.distinctBytes = field.byteValues.size();
        out.byteValues = topOf(field.byteValues, kTopBytes);

        if (!field.words.empty()) {
            std::map<i32, size_t> asI32;
            std::map<u32, size_t> asF32Bits;
            i32 lowI32 = std::numeric_limits<i32>::max();
            i32 highI32 = std::numeric_limits<i32>::min();
            f32 lowF32 = 0.0f;
            f32 highF32 = 0.0f;
            for (const auto& [bits, count] : field.words) {
                out.words += count;
                i32 signedValue = 0;
                f32 floatValue = 0.0f;
                std::memcpy(&signedValue, &bits, 4);
                std::memcpy(&floatValue, &bits, 4);
                asI32[signedValue] += count;
                lowI32 = std::min(lowI32, signedValue);
                highI32 = std::max(highI32, signedValue);
                if (plausibleFloat(floatValue)) {
                    if (out.plausibleF32 == 0) {
                        lowF32 = floatValue;
                        highF32 = floatValue;
                    } else {
                        lowF32 = std::min(lowF32, floatValue);
                        highF32 = std::max(highF32, floatValue);
                    }
                    asF32Bits[bits] += count;
                    out.plausibleF32 += count;
                }
            }
            out.minI32 = lowI32;
            out.maxI32 = highI32;
            out.minF32 = lowF32;
            out.maxF32 = highF32;
            out.topI32 = topOf(asI32, kTopValues);
            for (const auto& [bits, count] : topOf(asF32Bits, kTopValues)) {
                f32 value = 0.0f;
                std::memcpy(&value, &bits, 4);
                out.topF32.emplace_back(value, count);
            }
        }

        out.lists = field.lists;
        out.minElements = field.minElements;
        out.maxElements = field.maxElements;
        for (const auto& entry : field.strings) {
            out.strings += entry.second;
        }
        out.topStrings = topOf(field.strings, kTopValues);
        out.raw = field.raw;
        out.topRawSizes = topOf(field.rawSizes, kTopSizes);
        stats.fields.push_back(std::move(out));
    }
    return stats;
}

Result<ClassStats> fieldStats(const project::Catalog& catalog, const StatsRequest& request, const Progress& progress,
                              const CancelToken* cancel)
{
    std::map<std::filesystem::path, std::vector<const project::AssetEntry*>> byFile;
    for (const project::AssetEntry& asset : catalog.assets()) {
        if (asset.flag == request.flag && !asset.chunk.empty()) {
            byFile[asset.file].push_back(&asset);
        }
    }
    if (byFile.empty()) {
        return Error("no record of the catalog carries the class " + container::Record{request.flag, {}}.flagText());
    }

    StatsCollector collector(request.path);
    size_t done = 0;
    for (const auto& [path, entries] : byFile) {
        if (cancel != nullptr && cancel->cancelled()) {
            return Error("cancelled");
        }
        if (progress) {
            progress(done, byFile.size(), file::toUtf8(path.filename()));
        }
        ++done;
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            continue;
        }
        collector.noteFile();
        for (const project::AssetEntry* entry : entries) {
            const container::AssetRecord* record = pack->findRecord(entry->chunk);
            // a namespace record is not in the main list, so its range comes
            // from the catalog and is read out of the pack buffer directly
            const Span span = record ? record->span : Span{entry->offset, entry->offset + entry->size};
            collector.addRecord(pack->bytes(), span);
        }
    }
    if (progress) {
        progress(byFile.size(), byFile.size(), std::string());
    }
    return collector.build();
}

Result<ClassStats> fileStats(const std::filesystem::path& path, const FileStatsRequest& request)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return Error(data.error().message);
    }
    const ByteSpan bytes(*data);
    std::optional<container::List> root = container::parseList(bytes, Span{request.start, bytes.size()});
    if (!root) {
        return Error("no list starts at offset " + std::to_string(request.start) + " of " +
                     file::toUtf8(path.filename()));
    }
    StatsCollector collector;
    collector.noteFile();
    collector.setWalk(request.path);
    walk::forEach(bytes, *root, request.path, true, [&](const walk::Target& target) {
        if (target.hasFlag) {
            if (!request.accept.matches(target.flag)) {
                return;
            }
            collector.addRecord(bytes, target.flag, target.list);
        } else {
            collector.addList(bytes, target.list);
        }
    });
    return collector.build();
}

std::vector<std::array<u8, 4>> classesOfKind(const project::Catalog& catalog, AssetKind kind)
{
    std::map<std::array<u8, 4>, size_t> counts;
    for (const project::AssetEntry& asset : catalog.assets()) {
        if (asset.kind == kind && !asset.chunk.empty()) {
            ++counts[asset.flag];
        }
    }
    std::vector<std::pair<std::array<u8, 4>, size_t>> sorted(counts.begin(), counts.end());
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<std::array<u8, 4>> out;
    out.reserve(sorted.size());
    for (const auto& entry : sorted) {
        out.push_back(entry.first);
    }
    return out;
}

std::optional<std::array<u8, 4>> parseClassFlag(std::string_view text)
{
    const std::vector<std::string> parts = str::split(text, ',');
    if (parts.size() != 4) {
        return std::nullopt;
    }
    std::array<u8, 4> flag{};
    for (size_t i = 0; i < 4; ++i) {
        const std::string part = str::trim(parts[i]);
        if (part.empty() || part.find_first_not_of("0123456789") != std::string::npos) {
            return std::nullopt;
        }
        const unsigned long value = std::stoul(part);
        if (value > 255) {
            return std::nullopt;
        }
        flag[i] = static_cast<u8>(value);
    }
    return flag;
}

std::optional<std::vector<u32>> parseFieldPath(std::string_view text)
{
    std::vector<u32> path;
    if (str::trim(text).empty()) {
        return path;
    }
    // the schema spells a path with slashes and the switch was documented with
    // dots, so both separators are read
    std::string spelling(text);
    std::replace(spelling.begin(), spelling.end(), '/', '.');
    for (const std::string& part : str::split(spelling, '.')) {
        const std::string trimmed = str::trim(part);
        if (trimmed.empty() || trimmed.find_first_not_of("0123456789") != std::string::npos) {
            return std::nullopt;
        }
        path.push_back(static_cast<u32>(std::stoul(trimmed)));
    }
    return path;
}

} // namespace th::lab
