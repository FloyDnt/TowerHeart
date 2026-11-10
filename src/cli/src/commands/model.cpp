#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

namespace th::cli {

namespace {

/// The material chunk that governs a model mesh slot: the slot's own override
/// when it names one, otherwise the material named by the mesh record itself.
std::string effectiveMaterial(const geometry::ModelMesh& slot)
{
    if (!slot.materialChunk.empty()) {
        return slot.materialChunk;
    }
    return slot.mesh ? slot.mesh->materialChunk : std::string();
}

/// Highest frame count among the tracks of an animation: tracks may disagree,
/// and the loader keeps every one as read rather than picking a single count.
size_t maxFrameCount(const geometry::Animation& animation)
{
    size_t frames = 0;
    for (const geometry::BoneTrack& track : animation.tracks) {
        frames = std::max(frames, track.rotations.size());
    }
    return frames;
}

/// The packs of the installation given with --root: the catalog, its chunk
/// index, the cache of opened packs and the source the loader reads them
/// through. All stay null without --root.
struct InstallationSource
{
    std::unique_ptr<project::Catalog> catalog;
    std::unique_ptr<project::ChunkIndex> index;
    std::unique_ptr<project::PackCache> cache;
    std::unique_ptr<project::InstallationPacks> source;
};

/// Opens the installation given with --root into `packs`; returns 0, or the exit code of the failure.
int openInstallation(const Args& args, InstallationSource& packs)
{
    ContentRoot root{file::fromUtf8(args.get("root"))};
    if (!root.valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }
    Result<project::Catalog> built = project::Catalog::build(root);
    if (!built) {
        return fail(built.error().message);
    }
    packs.catalog = std::make_unique<project::Catalog>(std::move(*built));
    packs.index = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*packs.catalog));
    packs.cache = std::make_unique<project::PackCache>();
    packs.source = std::make_unique<project::InstallationPacks>(*packs.index, *packs.cache);
    return 0;
}

/// Returns the names of the bones without a parent; empty for a model without a skeleton.
std::vector<std::string> rootBones(const geometry::Model& model)
{
    std::vector<std::string> roots;
    if (model.hasSkeleton()) {
        for (const geometry::Bone& bone : model.skeleton->bones) {
            if (bone.parent < 0) {
                roots.push_back(bone.name);
            }
        }
    }
    return roots;
}

/// A loaded model with the pack it came from, the loader that resolves its
/// slots and clips, and the names of its root bones.
struct ModelReport
{
    const std::filesystem::path& path;
    const geometry::GeometryLoader& loader;
    const geometry::Model& model;
    const std::vector<std::string>& roots;
};

/// Returns one mesh slot of a model as JSON.
json::Value meshSlotJson(const geometry::GeometryLoader& loader, const geometry::ModelMesh& slot)
{
    const std::string material = effectiveMaterial(slot);
    json::Value item = json::Value::object();
    item.set("chunk", slot.chunk);
    item.set("name", slot.name);
    item.set("resolved", slot.mesh != nullptr);
    item.set("vertices", slot.mesh ? slot.mesh->vertices.size() : 0);
    item.set("triangles", slot.mesh ? slot.mesh->indices.size() / 3 : 0);
    item.set("skinned", slot.mesh ? slot.mesh->skinned : false);
    if (slot.mesh) {
        item.set("space", geometry::spaceName(slot.mesh->space));
        item.set("vertexColors", slot.mesh->hasVertexColors());
    }
    item.set("materialChunk", material);
    item.set("materialResolved", !material.empty() && bool(loader.material(material)));
    return item;
}

/// Returns one animation clip of a model as JSON.
json::Value animationJson(const geometry::GeometryLoader& loader, const std::string& clip)
{
    Result<geometry::Animation> anim = loader.loadAnimation(clip);
    json::Value item = json::Value::object();
    item.set("chunk", clip);
    item.set("resolved", bool(anim));
    if (anim) {
        item.set("name", anim->name);
        item.set("durationUs", anim->durationUs);
        if (anim->fps) {
            item.set("fps", *anim->fps);
        }
        item.set("frames", maxFrameCount(*anim));
        item.set("tracks", anim->tracks.size());
    }
    return item;
}

/// Returns the bone count and the root bones as JSON; a null value for a model without a skeleton.
json::Value skeletonJson(const ModelReport& report)
{
    json::Value skeleton;
    if (report.model.hasSkeleton()) {
        skeleton = json::Value::object();
        skeleton.set("boneCount", report.model.skeleton->bones.size());
        json::Value rootNames = json::Value::array();
        for (const std::string& name : report.roots) {
            rootNames.push(name);
        }
        skeleton.set("roots", std::move(rootNames));
    }
    return skeleton;
}

/// Prints the model, its mesh slots and its animation clips as JSON.
void printModelJson(const ModelReport& report)
{
    const geometry::Model& model = report.model;
    json::Value meshes = json::Value::array();
    for (const geometry::ModelMesh& slot : model.meshes) {
        meshes.push(meshSlotJson(report.loader, slot));
    }
    json::Value animations = json::Value::array();
    for (const std::string& clip : model.animations) {
        animations.push(animationJson(report.loader, clip));
    }
    json::Value skeleton = skeletonJson(report);
    json::Value out = json::Value::object();
    out.set("pack", file::toUtf8(report.path));
    out.set("chunk", model.chunk);
    out.set("name", model.name);
    out.set("skinned", model.skinned);
    out.set("hasSkeleton", model.hasSkeleton());
    if (!model.volumeSphere.empty()) {
        json::Value sphere = json::Value::object();
        sphere.set("x", model.volumeSphere.center.x);
        sphere.set("y", model.volumeSphere.center.y);
        sphere.set("z", model.volumeSphere.center.z);
        sphere.set("radius", model.volumeSphere.radius);
        out.set("volumeSphere", std::move(sphere));
    }
    out.set("skeleton", std::move(skeleton));
    out.set("meshes", std::move(meshes));
    out.set("animations", std::move(animations));
    printJson(out);
}

/// Returns what a mesh carries beside its triangles, each part led by two spaces; empty when it carries nothing.
std::string meshExtras(const geometry::Mesh& mesh)
{
    std::string beside;
    if (!mesh.bvh.empty()) {
        beside +=
            "  bvh " + std::to_string(mesh.bvh.nodes.size()) + " nodes, depth " + std::to_string(mesh.bvh.depth());
    }
    if (!mesh.boxes.empty()) {
        beside += "  volumes " + std::to_string(mesh.boxes.size());
    }
    if (!mesh.localNodes.empty()) {
        beside += "  local nodes " + std::to_string(mesh.localNodes.size());
    }
    if (mesh.isSpriteSheet()) {
        beside += "  sprite sheet " + std::to_string(mesh.indices.size() / 6) + " quads";
    }
    if (mesh.hasVertexColors()) {
        beside += "  vertex colours";
    }
    return beside;
}

/// Prints the count of mesh slots and one line per slot.
void printMeshSlots(const ModelReport& report)
{
    line("meshes     : {}", report.model.meshes.size());
    for (const geometry::ModelMesh& slot : report.model.meshes) {
        if (!slot.mesh) {
            line("  {}  {}  unresolved", slot.chunk, slot.name);
            continue;
        }
        const std::string material = effectiveMaterial(slot);
        const bool materialResolved = !material.empty() && bool(report.loader.material(material));
        const std::string beside = meshExtras(*slot.mesh);
        line("  {}  {}  {} vertices, {} triangles, {} in {} space  material {} ({}){}", slot.chunk, slot.name,
             slot.mesh->vertices.size(), slot.mesh->indices.size() / 3, slot.mesh->skinned ? "skinned" : "rigid",
             geometry::spaceName(slot.mesh->space), material.empty() ? "none" : material,
             materialResolved ? "resolved" : "unresolved", beside);
    }
}

/// Prints the count of animation clips and one line per clip.
void printAnimations(const ModelReport& report)
{
    line("animations : {}", report.model.animations.size());
    for (const std::string& clip : report.model.animations) {
        Result<geometry::Animation> anim = report.loader.loadAnimation(clip);
        if (!anim) {
            line("  {}  unresolved", clip);
            continue;
        }
        line("  {}  {}  {} frames, {} tracks{}", clip, anim->name, maxFrameCount(*anim), anim->tracks.size(),
             anim->fps ? (" at " + std::to_string(*anim->fps) + " fps") : std::string());
    }
}

/// Prints the model, its mesh slots and its animation clips as text.
void printModelText(const ModelReport& report)
{
    const geometry::Model& model = report.model;
    line("model      : {}  ({})", model.name, model.chunk);
    if (model.hasSkeleton()) {
        std::string rootList;
        for (const std::string& name : report.roots) {
            rootList += (rootList.empty() ? "" : ", ") + name;
        }
        line("skeleton   : {} bones, roots {}, {}", model.skeleton->bones.size(), rootList,
             model.skinned ? "skinned" : "not skinned");
    } else {
        line("skeleton   : none");
    }

    if (!model.volumeSphere.empty()) {
        line("volumes    : sphere of radius {} at ({}, {}, {}), the one of the mesh that carries them",
             model.volumeSphere.radius, model.volumeSphere.center.x, model.volumeSphere.center.y,
             model.volumeSphere.center.z);
    }
    printMeshSlots(report);
    printAnimations(report);
}

constexpr Argument kModelArguments[] = {
    {.name = "pack", .kind = Kind::File, .meaning = "the resource pack"},
    {.name = "chunk", .meaning = "the chunk of the model record"},
};
constexpr Option kModelOptions[] = {
    kJsonOption,
    {.name = "root",
     .kind = Kind::GameRoot,
     .placeholder = "<gameRoot>",
     .meaning = "game root: resolves the slots that name records of other packs"},
};
constexpr Form kModelForms[] = {
    {.id = "model",
     .usage = "thcli model <pack> <chunk> [--json] [--root <gameRoot>]",
     .description = "model: skeleton, mesh slots, animations; --root resolves slots of other packs",
     .arguments = kModelArguments,
     .options = kModelOptions},
};

} // namespace

const Description kModelDescription{.summary = "model: skeleton, mesh slots, animations", .forms = kModelForms};

int runModel(const Args& args)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli model <pack> <chunk> [--root <gameRoot>] [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const std::string& chunk = args.positional[1];
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }

    // With --root the loader also reaches into every other pack the chunk
    // index knows about; without it a slot naming another pack's record just
    // stays unresolved, the way a chunk-only lookup always has.
    InstallationSource packs;
    if (args.has("root")) {
        const int failed = openInstallation(args, packs);
        if (failed != 0) {
            return failed;
        }
    }

    const geometry::GeometryLoader loader(*pack, packs.source.get());
    Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return fail(model.error().message);
    }

    const std::vector<std::string> roots = rootBones(*model);
    const ModelReport report{path, loader, *model, roots};
    if (args.has("json")) {
        printModelJson(report);
        return 0;
    }
    printModelText(report);
    return 0;
}

} // namespace th::cli
