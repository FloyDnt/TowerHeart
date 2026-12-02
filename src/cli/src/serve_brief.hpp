#pragma once

#include <th/core/json.hpp>

#include <cstddef>

namespace th::cli {

/// The most bytes of the document of a line that writes which the server reads
/// to make its brief; a longer document is refused as too-large.
inline constexpr size_t kBriefSourceBytes = size_t{64} * 1024 * 1024;

/// The longest text of a member of a document that a brief keeps as it is.
inline constexpr size_t kBriefMemberBytes = 2048;

/// What a line that writes answers through the server when its document passes
/// the limit of size: `brief` (the bytes of the document and the limit), every
/// member of the document whose text takes at most kBriefMemberBytes and
/// `written` whole, `omitted` with the bytes of each other member (and the
/// items of an array), and `created` with the label and the id or the chunk of
/// every entity or record a copy or an add of the document made.
[[nodiscard]] json::Value briefOf(const json::Value& document, size_t bytes, size_t limit);

} // namespace th::cli
