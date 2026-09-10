#pragma once

#include <th/core/result.hpp>
#include <th/export/exporter.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::exporter {

/// Names of the presets this build carries, in the order a picker shows them;
/// "Custom" is always last and is also what ExportOptions::preset reads
/// before applyPreset() ever ran.
[[nodiscard]] const std::vector<std::string>& exportPresetNames();

/// `options` with the fields the named preset pins set over whatever it
/// already carried; a field the preset does not mention is left as `options`
/// had it, which is what lets a caller apply a preset first and let individual
/// flags override afterwards. Axes and scale carry no preset of their own:
/// glTF is Y up and the records already store geometry Y up (see Coordinate
/// Systems), and the game names no unit its world is measured in, so a preset
/// here would only invent a number. An unknown name is an error rather than a
/// silent "Custom".
[[nodiscard]] Result<ExportOptions> applyPreset(std::string_view name, ExportOptions options);

} // namespace th::exporter
