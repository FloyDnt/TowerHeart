#include <th/geometry/loader.hpp>

namespace th::geometry {

namespace {

const Error kNotImplemented("geometry parsing is not implemented yet (see the plan: Phase 3)");

bool flagIs(const container::AssetRecord& record, const std::array<u8, 4>& flag)
{
    return record.record.flag == flag;
}

} // namespace

int Skeleton::findBone(const std::string& boneName) const
{
    for (size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].name == boneName) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Skeleton::findSkinId(i32 skinId) const
{
    for (size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].skinId == skinId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

u32 Animation::frameCount() const
{
    // durations are in microseconds; frames are rounded to the nearest tick
    const double frames = static_cast<double>(durationUs) * fps / 1'000'000.0;
    return static_cast<u32>(frames + 0.5) + 1;
}

GeometryLoader::GeometryLoader(const container::Pack& pack) : m_pack(pack), m_records(pack.assetRecords()) {}

std::vector<const container::AssetRecord*> GeometryLoader::models() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kModel)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::meshes() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kMesh)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::animations() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kAnimation)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::materials() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (recordClass::isMaterial(r.record.flag)) {
            out.push_back(&r);
        }
    }
    return out;
}

const container::AssetRecord* GeometryLoader::find(const std::string& chunk) const
{
    for (const auto& r : m_records) {
        if (r.chunk == chunk) {
            return &r;
        }
    }
    return nullptr;
}

Result<Model> GeometryLoader::loadModel(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("model chunk not found: " + chunk);
    }
    return kNotImplemented;
}

Result<Mesh> GeometryLoader::loadMesh(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("mesh chunk not found: " + chunk);
    }
    return kNotImplemented;
}

Result<Skeleton> GeometryLoader::loadSkeleton(const std::string& modelChunk) const
{
    if (!find(modelChunk)) {
        return Error("model chunk not found: " + modelChunk);
    }
    return kNotImplemented;
}

Result<Animation> GeometryLoader::loadAnimation(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("animation chunk not found: " + chunk);
    }
    return kNotImplemented;
}

Result<Material> GeometryLoader::loadMaterial(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("material chunk not found: " + chunk);
    }
    return kNotImplemented;
}

} // namespace th::geometry
