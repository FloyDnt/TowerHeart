#include <th/core/asset.hpp>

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
    case AssetKind::Unknown: return "unknown";
    }
    return "?";
}

} // namespace th
