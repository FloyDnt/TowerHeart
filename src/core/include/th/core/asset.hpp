#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace th {

/// Coarse asset categories shared by the catalog, the UI, the CLI and the
/// exporters. The exact record class lives next to the entry; this is the
/// user facing family.
enum class AssetKind
{
    Model,
    Mesh,
    Animation,
    Texture,
    Material,
    Shader,
    Sound,
    Voice,
    Script,
    Template,
    Effect,
    Action,
    Editor,
    Map,
    Video,
    Speech,
    Font,
    Text,
    Peripheral, // scripts and presets of the peripheral lighting system, loose files only
    Layout,     // a window of the interface: the control tree of a record of item 39
    Unknown
};

[[nodiscard]] const char* assetKindName(AssetKind kind);

/// Identifies one asset anywhere in the installation by a key that survives a
/// catalog rebuild: the file relative to the installation root plus the
/// record chunk (empty for loose files: maps, video and the rest). `kind` and
/// `name` ride along for display but play no part in equality or hashing.
struct AssetRef
{
    AssetKind kind = AssetKind::Unknown;
    std::filesystem::path file; // relative to the root, forward slashes (UTF-8)
    std::string chunk;          // record chunk inside a pack (empty for loose files)
    std::string name;

    [[nodiscard]] bool operator==(const AssetRef& other) const { return file == other.file && chunk == other.chunk; }
    [[nodiscard]] bool operator!=(const AssetRef& other) const { return !(*this == other); }

    /// Human readable form for bookmarks: "<relative file>|<chunk>".
    [[nodiscard]] std::string toString() const;
    [[nodiscard]] static AssetRef fromString(std::string_view text);

    /// Builds the key of a catalog entry. `absoluteFile` is the entry's file
    /// field; `root` is the installation root it is relative to.
    [[nodiscard]] static AssetRef makeRef(AssetKind kind, const std::filesystem::path& absoluteFile, std::string chunk,
                                          std::string name, const std::filesystem::path& root);
};

} // namespace th
