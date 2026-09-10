#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/model_exporter.hpp>
#include <th/export/obj_writer.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>
#include <th/project/installation_packs.hpp>

#include <cmath>
#include <set>
#include <unordered_map>

namespace th::exporter {

namespace {

Mat4 mul(const Mat4& a, const Mat4& b)
{
    Mat4 out;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            f32 sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(row, k) * b.at(k, col);
            }
            out.at(row, col) = sum;
        }
    }
    return out;
}

Vec3 transformPoint(const Vec3& v, const Mat4& m)
{
    return Vec3{v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0) + m.at(3, 0),
                v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1) + m.at(3, 1),
                v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2) + m.at(3, 2)};
}

Vec3 transformDirection(const Vec3& v, const Mat4& m)
{
    return Vec3{v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0),
                v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1),
                v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2)};
}

/// The storage space of a skinned mesh onto game space: (x, y, z) -> (x, -z, y),
/// row vectors. Identity for data already stored in game space.
Mat4 spaceToGame(geometry::Space space)
{
    Mat4 out;
    if (space != geometry::Space::Skin) {
        return out;
    }
    out.at(1, 1) = 0;
    out.at(1, 2) = 1;
    out.at(2, 1) = -1;
    out.at(2, 2) = 0;
    return out;
}

/// Rest pose palette of one slot, mirroring geometry::skinVertices: entry i is
/// inverseBind[i] * world(bone of skin id i), and the world matrix whole where
/// a rigid slot stores no bind matrices. The space change from skin to game
/// rides inside the bind matrices.
std::vector<Mat4> restPalette(const geometry::Mesh& mesh, const geometry::Skeleton& skeleton,
                              const std::vector<Mat4>& worlds)
{
    std::vector<Mat4> palette;
    palette.reserve(mesh.skinIds.size());
    for (size_t i = 0; i < mesh.skinIds.size(); ++i) {
        Mat4 world;
        const int bone = skeleton.findSkinId(mesh.skinIds[i]);
        if (bone >= 0 && static_cast<size_t>(bone) < worlds.size()) {
            world = worlds[static_cast<size_t>(bone)];
        }
        palette.push_back(i < mesh.inverseBind.size() ? mul(mesh.inverseBind[i], world) : world);
    }
    return palette;
}

/// Puts the vertices of a slot into game space: the rest pose where the slot
/// rides a bone palette, the plain space rotation where it does not. The raw
/// vertex block is dropped on the way, since nothing downstream reads it.
geometry::Mesh poseIntoGameSpace(const geometry::Mesh& mesh, const geometry::Skeleton* skeleton,
                                 const std::vector<Mat4>& worlds)
{
    geometry::Mesh out = mesh;
    out.rawVertices.clear();
    out.rawVertices.shrink_to_fit();
    if (skeleton == nullptr || mesh.skinIds.empty()) {
        const Mat4 rotation = spaceToGame(mesh.space);
        if (mesh.space != geometry::Space::Skin) {
            return out;
        }
        for (geometry::Vertex& vertex : out.vertices) {
            vertex.position = transformPoint(vertex.position, rotation);
            vertex.normal = transformDirection(vertex.normal, rotation);
        }
        out.space = geometry::Space::Game;
        return out;
    }

    const std::vector<Mat4> palette = restPalette(mesh, *skeleton, worlds);
    // a rigid slot stores no weights: every vertex rides its one bone whole
    if (mesh.inverseBind.empty() && palette.size() == 1) {
        for (geometry::Vertex& vertex : out.vertices) {
            vertex.position = transformPoint(vertex.position, palette[0]);
            vertex.normal = transformDirection(vertex.normal, palette[0]);
        }
        out.space = geometry::Space::Game;
        return out;
    }
    for (size_t v = 0; v < out.vertices.size(); ++v) {
        const geometry::Vertex& source = mesh.vertices[v];
        Vec3 position;
        Vec3 normal;
        for (size_t k = 0; k < 4; ++k) {
            const f32 weight = source.boneWeight[k];
            if (weight <= 0 || source.boneIndex[k] >= palette.size()) {
                continue;
            }
            const Mat4& matrix = palette[source.boneIndex[k]];
            const Vec3 p = transformPoint(source.position, matrix);
            const Vec3 n = transformDirection(source.normal, matrix);
            position.x += weight * p.x;
            position.y += weight * p.y;
            position.z += weight * p.z;
            normal.x += weight * n.x;
            normal.y += weight * n.y;
            normal.z += weight * n.z;
        }
        out.vertices[v].position = position;
        out.vertices[v].normal = normal;
    }
    out.space = geometry::Space::Game;
    return out;
}

/// The material chunk that governs a slot: the override the model carries,
/// otherwise the one the mesh record names itself.
std::string effectiveMaterial(const geometry::ModelMesh& slot)
{
    if (!slot.materialChunk.empty()) {
        return slot.materialChunk;
    }
    return slot.mesh ? slot.mesh->materialChunk : std::string();
}

/// Fields a material may keep its normal map in: 42 on some shader classes,
/// 50 on others, a plain number on the rest, and a number never reaches the
/// slot list, so asking for both in turn needs no table of classes. Field 42
/// also holds a reflection cube map on part of the game, which is why the
/// caller takes the first of these that turns into a flat picture rather than
/// the first that exists.
constexpr u32 kNormalFields[] = {geometry::materialSlot::kNormalMap, geometry::materialSlot::kSecondMap};

/// Name a written picture takes: the stored file name without its extension,
/// or the chunk when the slot carries none.
std::string pictureName(const geometry::TextureSlot& slot)
{
    std::string name = slot.name;
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        name.resize(dot);
    }
    return name.empty() ? slot.chunk : name;
}

/// Reads pictures once per chunk and hands out the index of the entry in the
/// texture list of the scene, -1 for a slot no pack holds or no reader takes.
class TextureTable
{
public:
    TextureTable(const container::Pack& pack, const geometry::PackSource* source, GltfScene& scene,
                 std::vector<std::string>& warnings)
        : m_pack(pack), m_source(source), m_scene(scene), m_warnings(warnings)
    {}

    int add(const geometry::TextureSlot& slot)
    {
        if (slot.chunk.empty()) {
            return -1;
        }
        if (const auto known = m_known.find(slot.chunk); known != m_known.end()) {
            return known->second;
        }
        const int index = load(slot);
        m_known.emplace(slot.chunk, index);
        return index;
    }

    /// The picture behind an index, for the reader that decides how the alpha
    /// of a material is meant to be read.
    [[nodiscard]] const image::Image* pictureAt(int index) const
    {
        if (index < 0 || static_cast<size_t>(index) >= m_scene.textures.size()) {
            return nullptr;
        }
        return m_scene.textures[static_cast<size_t>(index)].image.get();
    }

private:
    int load(const geometry::TextureSlot& slot)
    {
        const container::Pack* home = m_pack.findRecord(slot.chunk) != nullptr ? &m_pack : nullptr;
        if (home == nullptr && m_source != nullptr) {
            home = m_source->packFor(slot.chunk);
        }
        if (home == nullptr) {
            m_warnings.push_back("no pack of the installation holds the picture " + slot.chunk);
            return -1;
        }
        Result<image::Image> picture = image::TextureLoader(*home).load(slot.chunk);
        if (!picture) {
            m_warnings.push_back(picture.error().message);
            return -1;
        }
        if (picture->cubeMap) {
            m_warnings.push_back("field " + std::to_string(slot.field) + " names the cube map " + slot.chunk +
                                 ", which a glTF material cannot hold");
            return -1;
        }
        GltfTexture texture;
        texture.chunk = slot.chunk;
        texture.name = pictureName(slot);
        texture.image = std::make_shared<const image::Image>(std::move(*picture));
        m_scene.textures.push_back(std::move(texture));
        return static_cast<int>(m_scene.textures.size()) - 1;
    }

    const container::Pack& m_pack;
    const geometry::PackSource* m_source = nullptr;
    GltfScene& m_scene;
    std::vector<std::string>& m_warnings;
    std::unordered_map<std::string, int> m_known;
};

/// The mesh as the record stores it, without the raw vertex block nothing
/// downstream reads.
geometry::Mesh stored(const geometry::Mesh& mesh)
{
    geometry::Mesh out = mesh;
    out.rawVertices.clear();
    out.rawVertices.shrink_to_fit();
    return out;
}

/// One loader per pack the shared clips come from; the pack a loader keeps a
/// reference to has to stay open beside it.
struct OpenPack
{
    std::shared_ptr<const container::Pack> pack;
    std::unique_ptr<geometry::GeometryLoader> loader;
};

/// The shared clips the skeleton plays, scored by bone names the way the
/// viewer of the application lists them, the ones the record names itself
/// left out.
void loadSharedClips(const geometry::Skeleton& skeleton, const std::set<std::string>& own, const ExportContext& context,
                     GltfScene& scene, std::vector<std::string>& warnings)
{
    const Result<std::shared_ptr<const project::AnimationIndex>> index = context.animationIndex();
    if (!index) {
        warnings.push_back("no shared clips: " + index.error().message);
        return;
    }
    std::unordered_map<u32, OpenPack> packs;
    for (const project::AnimationMatch& matched : (*index)->match(skeleton)) {
        const project::AnimationSignature& signature = (*index)->clips()[matched.clip];
        if (own.count(signature.chunk) != 0) {
            continue;
        }
        auto opened = packs.find(signature.file);
        if (opened == packs.end()) {
            OpenPack entry;
            const std::filesystem::path& file = (*index)->files()[signature.file];
            Result<std::shared_ptr<const container::Pack>> pack = context.openPack(file);
            if (pack) {
                entry.pack = *pack;
                entry.loader = std::make_unique<geometry::GeometryLoader>(*entry.pack);
            } else {
                warnings.push_back(file::toUtf8(file) + ": " + pack.error().message);
            }
            opened = packs.emplace(signature.file, std::move(entry)).first;
        }
        if (!opened->second.loader) {
            continue;
        }
        Result<geometry::Animation> clip = opened->second.loader->loadAnimation(signature.chunk);
        if (!clip) {
            warnings.push_back(signature.chunk + ": " + clip.error().message);
            continue;
        }
        scene.animations.push_back(std::move(*clip));
    }
}

} // namespace

const char* clipSelectionName(ClipSelection selection)
{
    switch (selection) {
    case ClipSelection::None: return "none";
    case ClipSelection::All: return "all";
    case ClipSelection::Own: break;
    }
    return "own";
}

bool clipSelectionFromName(std::string_view name, ClipSelection& out)
{
    if (name == "none") {
        out = ClipSelection::None;
    } else if (name == "own") {
        out = ClipSelection::Own;
    } else if (name == "all") {
        out = ClipSelection::All;
    } else {
        return false;
    }
    return true;
}

Result<GltfScene> buildGltfScene(const container::Pack& pack, const std::string& chunk, const ExportContext& context,
                                 std::vector<std::string>& warnings, ClipSelection clips, SkinPose pose,
                                 bool* hasSkeleton)
{
    const bool rest = pose == SkinPose::Rest;
    project::PackCache own;
    project::PackCache& packs = context.packs != nullptr ? *context.packs : own;
    std::unique_ptr<project::InstallationPacks> source;
    if (const project::ChunkIndex* index = context.chunkIndex(); index != nullptr) {
        source = std::make_unique<project::InstallationPacks>(*index, packs);
    }

    const geometry::GeometryLoader loader(pack, source.get());
    const Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return model.error();
    }
    if (hasSkeleton != nullptr) {
        *hasSkeleton = model->hasSkeleton();
    }

    GltfScene scene;
    scene.name = model->name.empty() ? model->chunk : model->name;
    if (model->hasSkeleton() && !rest) {
        scene.skeleton = *model->skeleton;
    }
    if (model->scale.x != 1.0f || model->scale.y != 1.0f || model->scale.z != 1.0f) {
        warnings.push_back("the record carries a scale of " +
                           str::format("{}, {}, {}", model->scale.x, model->scale.y, model->scale.z) +
                           ", which the document leaves out: the geometry goes out at record size");
    }

    // the pose a model opens in: every bone on its rest local matrix
    std::vector<Mat4> worlds;
    const geometry::Skeleton* skeleton = model->hasSkeleton() ? &*model->skeleton : nullptr;
    if (skeleton != nullptr) {
        worlds = geometry::poseSkeleton(*skeleton, geometry::Animation{}, {}, 0);
    }

    TextureTable textures(pack, source.get(), scene, warnings);
    std::unordered_map<std::string, int> materialIndex;
    for (const geometry::ModelMesh& slot : model->meshes) {
        GltfPart part;
        part.name = slot.name.empty() ? slot.chunk : slot.name;
        if (!slot.mesh) {
            warnings.push_back("no pack of the installation holds the mesh " + slot.chunk);
            scene.parts.push_back(std::move(part));
            continue;
        }
        if (!slot.mesh->name.empty()) {
            part.name = slot.mesh->name;
        }
        const geometry::Mesh& mesh = *slot.mesh;
        const bool palette = skeleton != nullptr && !mesh.skinIds.empty();
        if (rest) {
            // the palette applied once here: a skinned slot becomes game
            // space geometry and a rigid one carries the matrix of its bone,
            // which is what poseIntoGameSpace() does to either
            part.mesh = poseIntoGameSpace(mesh, skeleton, worlds);
        } else if (palette && !mesh.inverseBind.empty()) {
            // a skinned slot keeps the space of the record: the bind matrices
            // carry the change into game space, and the skin applies them
            part.mesh = stored(mesh);
            part.inverseBind = mesh.inverseBind;
            for (const i32 skinId : mesh.skinIds) {
                part.joints.push_back(skeleton->findSkinId(skinId));
            }
        } else if (palette && mesh.skinIds.size() == 1 && skeleton->findSkinId(mesh.skinIds[0]) >= 0) {
            // a rigid slot follows its one bone whole, so it hangs under the
            // node of the bone as the record stores it
            part.mesh = stored(mesh);
            part.bone = skeleton->findSkinId(mesh.skinIds[0]);
        } else {
            if (palette) {
                warnings.push_back("the slot " + part.name + " carries a palette of " +
                                   std::to_string(mesh.skinIds.size()) +
                                   " entries without bind matrices, so it goes out posed and without a skin");
            }
            part.mesh = poseIntoGameSpace(mesh, skeleton, worlds);
        }

        const std::string materialChunk = effectiveMaterial(slot);
        if (!materialChunk.empty()) {
            const auto known = materialIndex.find(materialChunk);
            if (known != materialIndex.end()) {
                part.material = known->second;
            } else {
                const Result<std::shared_ptr<const geometry::Material>> material = loader.material(materialChunk);
                int index = -1;
                if (!material) {
                    warnings.push_back(material.error().message);
                } else {
                    GltfMaterial entry;
                    entry.name = (*material)->name.empty() ? materialChunk : (*material)->name;
                    if (const geometry::TextureSlot* diffuse = (*material)->diffuse(); diffuse != nullptr) {
                        entry.baseColorTexture = textures.add(*diffuse);
                    }
                    for (const u32 field : kNormalFields) {
                        const geometry::TextureSlot* normal = (*material)->slot(field);
                        if (normal == nullptr) {
                            continue;
                        }
                        entry.normalTexture = textures.add(*normal);
                        if (entry.normalTexture >= 0) {
                            break;
                        }
                    }
                    // the records name no transparency: the one reading that
                    // holds is the coverage mask the renderer alpha tests by,
                    // and it lives in the alpha of the colour map
                    if (const image::Image* picture = textures.pictureAt(entry.baseColorTexture); picture != nullptr) {
                        if (picture->cutoutAlpha) {
                            entry.alphaMode = GltfAlphaMode::Mask;
                            entry.alphaCutoff = 0.5f; // the threshold the renderer discards at
                        } else if (image::alphaShapeOf(*picture).solidShare() < 0.999) {
                            warnings.push_back("the material " + materialChunk +
                                               " carries alpha the record does not explain, so the document says "
                                               "OPAQUE");
                        }
                    }
                    scene.materials.push_back(std::move(entry));
                    index = static_cast<int>(scene.materials.size()) - 1;
                }
                materialIndex.emplace(materialChunk, index);
                part.material = index;
            }
        }
        scene.parts.push_back(std::move(part));
    }

    if (clips != ClipSelection::None && !rest) {
        if (skeleton == nullptr) {
            if (!model->animations.empty()) {
                warnings.push_back("the record names " + std::to_string(model->animations.size()) +
                                   " clips but carries no skeleton to play them, so they stay out");
            }
        } else {
            std::set<std::string> ownClips;
            for (const std::string& clipChunk : model->animations) {
                if (!ownClips.insert(clipChunk).second) {
                    continue;
                }
                Result<geometry::Animation> clip = loader.loadAnimation(clipChunk);
                if (!clip) {
                    warnings.push_back(clipChunk + ": " + clip.error().message);
                    continue;
                }
                scene.animations.push_back(std::move(*clip));
            }
            if (clips == ClipSelection::All) {
                loadSharedClips(*skeleton, ownClips, context, scene, warnings);
            }
        }
    }
    return scene;
}

bool ModelExporter::accepts(AssetKind kind) const
{
    return kind == AssetKind::Model;
}

Result<ExportOutput> ModelExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                        const ExportContext& context, const ProgressCallback& progress,
                                        const CancelToken& cancel)
{
    const std::string format = str::toLower(options.modelFormat);
    if (asset.chunk.empty()) {
        return Error("a model is a record of a pack, and this asset names none");
    }
    ClipSelection clips = ClipSelection::Own;
    if (!clipSelectionFromName(str::toLower(options.animations), clips)) {
        return Error("unknown animation selection: " + options.animations + " (own | all | none)");
    }
    if (format != "obj" && format != "gltf" && format != "glb") {
        return Error("unknown model format: " + options.modelFormat);
    }

    progress({0.1f, "reading the pack"});
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(context.resolve(asset));
    if (!pack) {
        return pack.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    if (format == "obj") {
        progress({0.3f, "reading the model"});
        ExportOutput output;
        bool hasSkeleton = false;
        const Result<GltfScene> scene = buildGltfScene(**pack, asset.chunk, context, output.warnings,
                                                       ClipSelection::None, SkinPose::Rest, &hasSkeleton);
        if (!scene) {
            return scene.error();
        }
        if (hasSkeleton) {
            output.warnings.push_back("the record carries a skeleton, and OBJ carries no skin, so the document "
                                      "holds its rest pose without one");
        }
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }

        progress({0.7f, "writing"});
        ObjOptions writerOptions;
        writerOptions.overwrite = options.overwrite;
        writerOptions.baseName = target.baseName;
        const Result<ObjOutput> written = writeObj(*scene, target.file("obj"), writerOptions);
        if (!written) {
            return written.error();
        }
        output.written = written->files;
        output.bytes = written->bytes;
        output.warnings.insert(output.warnings.end(), written->warnings.begin(), written->warnings.end());
        return output;
    }

    GltfOptions writerOptions;
    writerOptions.binary = format == "glb";
    writerOptions.embedTextures = options.embedTextures;
    writerOptions.overwrite = options.overwrite;
    writerOptions.baseName = target.baseName;

    progress({0.3f, "reading the model"});
    ExportOutput output;
    const Result<GltfScene> scene = buildGltfScene(**pack, asset.chunk, context, output.warnings, clips);
    if (!scene) {
        return scene.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    progress({0.7f, "writing"});
    const Result<GltfOutput> written =
        writeGltf(*scene, target.file(writerOptions.binary ? "glb" : "gltf"), writerOptions);
    if (!written) {
        return written.error();
    }
    output.written = written->files;
    output.bytes = written->bytes;
    output.warnings.insert(output.warnings.end(), written->warnings.begin(), written->warnings.end());
    return output;
}

} // namespace th::exporter
