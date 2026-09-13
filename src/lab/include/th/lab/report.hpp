#pragma once

#include <th/core/json.hpp>
#include <th/lab/address.hpp>
#include <th/lab/diff.hpp>
#include <th/lab/find.hpp>
#include <th/lab/hex.hpp>
#include <th/lab/stats.hpp>

#include <optional>
#include <string>

namespace th::lab {

/// One line naming what a command is looking at.
[[nodiscard]] std::string describe(const Target& target);
[[nodiscard]] json::Value targetJson(const Target& target);

[[nodiscard]] std::string renderHex(const HexDump& dump);
[[nodiscard]] json::Value hexJson(const HexDump& dump);

/// `field`, when set, prints that field id alone and in full.
[[nodiscard]] std::string renderStats(const ClassStats& stats, std::optional<u32> field = {});
[[nodiscard]] json::Value statsJson(const ClassStats& stats, std::optional<u32> field = {});

[[nodiscard]] std::string renderDiff(const RecordDiff& diff);
[[nodiscard]] json::Value diffJson(const RecordDiff& diff);

[[nodiscard]] std::string renderFind(const FindResult& result, const FindQuery& query);
[[nodiscard]] json::Value findJson(const FindResult& result, const FindQuery& query);

} // namespace th::lab
