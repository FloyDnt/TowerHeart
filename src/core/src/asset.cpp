#include <th/core/asset.hpp>
#include <th/core/file.hpp>

namespace th {

const char* assetKindName(AssetKind kind)
{
    switch (kind) {
    case AssetKind::Model: return "model";
    case AssetKind::Mesh: return "mesh";
    case AssetKind::Animation: return "animation";
    case AssetKind::Texture: return "texture";
    case AssetKind::Material: return "material";
    case AssetKind::Shader: return "shader";
    case AssetKind::Sound: return "sound";
    case AssetKind::Voice: return "voice";
    case AssetKind::Script: return "script";
    case AssetKind::Template: return "template";
    case AssetKind::Effect: return "effect";
    case AssetKind::Action: return "action";
    case AssetKind::Editor: return "editor";
    case AssetKind::Map: return "map";
    case AssetKind::Video: return "video";
    case AssetKind::Speech: return "speech";
    case AssetKind::Font: return "font";
    case AssetKind::Text: return "text";
    case AssetKind::Peripheral: return "peripheral";
    case AssetKind::Layout: return "layout";
    case AssetKind::Unknown: return "unknown";
    }
    return "?";
}

std::string AssetRef::toString() const
{
    return file::toUtf8(file) + "|" + chunk;
}

AssetRef AssetRef::fromString(std::string_view text)
{
    AssetRef ref;
    const size_t sep = text.find('|');
    if (sep == std::string_view::npos) {
        ref.file = file::fromUtf8(text);
        return ref;
    }
    ref.file = file::fromUtf8(text.substr(0, sep));
    ref.chunk = std::string(text.substr(sep + 1));
    return ref;
}

AssetRef AssetRef::makeRef(AssetKind kind, const std::filesystem::path& absoluteFile, std::string chunk,
                           std::string name, const std::filesystem::path& root)
{
    AssetRef ref;
    ref.kind = kind;
    // round-tripped through UTF-8 so the key always uses forward slashes,
    // matching what the catalog cache stores and independent of how the two
    // paths were spelled on disk
    ref.file = file::fromUtf8(file::toUtf8(absoluteFile.lexically_relative(root)));
    ref.chunk = std::move(chunk);
    ref.name = std::move(name);
    return ref;
}

} // namespace th
