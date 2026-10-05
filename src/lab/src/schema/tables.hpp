#pragma once

#include <th/lab/schema.hpp>

#include <span>

namespace th::lab::tables {

/// One table per format note. Every table is constexpr data: the schema costs
/// nothing at start up and reads no file.
[[nodiscard]] std::span<const ClassSchema> models();
[[nodiscard]] std::span<const ClassSchema> materials();
[[nodiscard]] std::span<const ClassSchema> audio();
[[nodiscard]] std::span<const ClassSchema> maps();
[[nodiscard]] std::span<const ClassSchema> text();
[[nodiscard]] std::span<const ClassSchema> templates();
[[nodiscard]] std::span<const ClassSchema> packs();
[[nodiscard]] std::span<const ClassSchema> interfaceLayouts();

} // namespace th::lab::tables
