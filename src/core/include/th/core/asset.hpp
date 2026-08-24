#pragma once

#include <filesystem>
#include <string>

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
    Unknown
};

[[nodiscard]] const char* assetKindName(AssetKind kind);

/// Identifies one asset anywhere in the installation.
struct AssetRef
{
    AssetKind kind = AssetKind::Unknown;
    std::filesystem::path file; // pack, map or loose file
    std::string chunk;          // record chunk inside a pack (empty for loose files)
    std::string name;
};

} // namespace th
