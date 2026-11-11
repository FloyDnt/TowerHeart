#pragma once

#include <th/container/tree.hpp>
#include <th/core/json.hpp>
#include <th/lab/address.hpp>
#include <th/lab/diff.hpp>
#include <th/lab/find.hpp>
#include <th/lab/hex.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/stats.hpp>

#include <optional>
#include <string>

namespace th::lab {

/// One line naming what a command is looking at.
[[nodiscard]] std::string describe(const Target& target);
[[nodiscard]] json::Value targetJson(const Target& target);

[[nodiscard]] std::string renderHex(const HexDump& dump);
[[nodiscard]] json::Value hexJson(const HexDump& dump);

/// The structure tree with the name the schema gives every field it knows.
[[nodiscard]] std::string renderTree(const container::Node& root, const ClassSchema* schema, int maxDepth);
/// The same tree as JSON, cut where the text is: every node with its "id",
/// "offset", "size", "type" (list, record, string, int32, floats, raw), the
/// "name" the schema gives it (empty when none), a leaf its "value" as the text
/// shows it, a list or a record its "entries" and a record its "class", then
/// its "children" and "cut", whether the limits left children of it out.
[[nodiscard]] json::Value treeJson(const container::Node& root, const ClassSchema* schema, int maxDepth);

/// `field`, when set, prints that field id alone and in full. A field the
/// schema does not name and that at least one record in a hundred carries is
/// marked with a question mark: that is the list of what is still unknown.
[[nodiscard]] std::string renderStats(const ClassStats& stats, std::optional<u32> field = {},
                                      const ClassSchema* schema = nullptr);
[[nodiscard]] json::Value statsJson(const ClassStats& stats, std::optional<u32> field = {},
                                    const ClassSchema* schema = nullptr);

/// Share a field has to reach before an unnamed one is worth reporting.
inline constexpr double kUnknownShare = 0.01;

/// Only the fields the schema does not name: what they hold and how often they
/// are there.
[[nodiscard]] std::string renderUnknown(const ClassStats& stats, const ClassSchema* schema, double minShare);
[[nodiscard]] json::Value unknownJson(const ClassStats& stats, const ClassSchema* schema, double minShare);

[[nodiscard]] std::string renderDiff(const RecordDiff& diff, const ClassSchema* schema = nullptr);
[[nodiscard]] json::Value diffJson(const RecordDiff& diff);

[[nodiscard]] std::string renderFind(const FindResult& result, const FindQuery& query);
[[nodiscard]] json::Value findJson(const FindResult& result, const FindQuery& query);

/// Every class of the schema: name, flag, scope, field count and how many of
/// its fields are a fact rather than a hypothesis.
[[nodiscard]] std::string renderSchemaList();
[[nodiscard]] json::Value schemaListJson();

/// The fields of one class: path, name, type, confidence, whether every
/// record carries it, and the meaning the note gives it.
[[nodiscard]] std::string renderSchemaClass(const ClassSchema& schema);
[[nodiscard]] json::Value schemaClassJson(const ClassSchema& schema);

/// The table a format note carries by hand: path, name, type and confidence.
/// The note writes the meaning itself, so this does not invent one.
[[nodiscard]] std::string renderSchemaMarkdown(const ClassSchema& schema);

} // namespace th::lab
