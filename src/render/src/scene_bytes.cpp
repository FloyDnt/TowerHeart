// What a scene of a document holds: on the card by the objects its items
// share, in the memory of the process by everything its CPU side allocated
// (the meshes with their hierarchies and boxes, the pictures, the matrices of
// the copies, the picks), each vector by what it reserved. A kept scene is
// weighed by these against a budget.

#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/scene.hpp>

#include <string>
#include <unordered_set>
#include <vector>

namespace th::render {
namespace {

/// What a vector reserved for its elements.
template <typename T>
u64 heldBy(const std::vector<T>& values)
{
    return values.capacity() * sizeof(T);
}

u64 heldBy(const std::string& text)
{
    // the characters of a text past the buffer a string holds in itself
    return text.capacity() > 15 ? text.capacity() + 1 : 0;
}

/// Counts every object once, whichever items or parts share it.
class Tally
{
public:
    void add(const void* object, u64 bytes)
    {
        if (object != nullptr && m_seen.insert(object).second) {
            m_bytes += bytes;
        }
    }

    void addTexture(const std::shared_ptr<GpuTexture>& texture)
    {
        if (texture) {
            add(texture.get(), texture->bytes());
        }
    }

    void addTerrain(const std::shared_ptr<TerrainMaps>& maps)
    {
        if (!maps || !m_seen.insert(maps.get()).second) {
            return;
        }
        m_bytes += maps->cells.bytes();
        for (const GpuTexture& side : maps->sides) {
            m_bytes += side.bytes();
        }
    }

    void addMesh(const geometry::Mesh* mesh)
    {
        if (mesh == nullptr || !m_seen.insert(mesh).second) {
            return;
        }
        m_bytes += sizeof(geometry::Mesh) + heldBy(mesh->vertices) + heldBy(mesh->rawVertices) + heldBy(mesh->indices) +
                   heldBy(mesh->inverseBind) + heldBy(mesh->skinIds) + heldBy(mesh->bvh.nodes) +
                   heldBy(mesh->bvh.order) + heldBy(mesh->boxes) + heldBy(mesh->localNodes) + heldBy(mesh->boneBoxes) +
                   heldBy(mesh->spriteAnchors) + heldBy(mesh->chunk) + heldBy(mesh->name) +
                   heldBy(mesh->materialChunk) + heldBy(mesh->materialName) + heldBy(mesh->storedMaterialChunk);
    }

    void addImage(const image::Image* picture)
    {
        if (picture == nullptr || !m_seen.insert(picture).second) {
            return;
        }
        m_bytes += sizeof(image::Image) + heldBy(picture->levels);
        for (const image::MipLevel& level : picture->levels) {
            m_bytes += level.data.capacity();
        }
    }

    void addLook(const MaterialLook& look)
    {
        addImage(look.normalMap.get());
        addImage(look.specularMap.get());
        addImage(look.mask.get());
    }

    void addBytes(u64 bytes) { m_bytes += bytes; }

    [[nodiscard]] u64 bytes() const { return m_bytes; }

private:
    std::unordered_set<const void*> m_seen;
    u64 m_bytes = 0;
};

} // namespace

u64 videoBytesOf(const Scene& scene)
{
    Tally tally;
    for (const DrawItem& item : scene.items) {
        if (item.mesh) {
            tally.add(item.mesh.get(), item.mesh->bytes());
        }
        if (item.instances) {
            tally.add(item.instances.get(), item.instances->bytes());
        }
        tally.addTexture(item.material.diffuse);
        tally.addTexture(item.material.normalMap);
        tally.addTexture(item.material.specularMap);
        tally.addTexture(item.material.mask);
        tally.addTerrain(item.material.terrain);
    }
    return tally.bytes();
}

u64 privateBytesOf(const MapScene& scene)
{
    Tally tally;
    for (const TerrainTile& tile : scene.tiles) {
        tally.addMesh(&tile.mesh);
    }
    tally.addMesh(&scene.water);
    for (const WaterBasinQuad& basin : scene.basins) {
        tally.addMesh(&basin.mesh);
    }
    tally.addImage(&scene.palette);
    tally.addImage(&scene.terrain.cells);
    tally.addImage(&scene.terrain.atlas);
    for (const image::Image& side : scene.terrain.sides) {
        tally.addImage(&side);
    }
    for (const MapModel& model : scene.objects.models) {
        for (const MapModelPart& part : model.parts) {
            tally.addMesh(part.mesh.get());
            tally.addImage(part.diffuse.get());
            tally.addLook(part.look);
            tally.addBytes(heldBy(part.textureChunk));
        }
        tally.addBytes(heldBy(model.parts) + heldBy(model.transforms) + heldBy(model.instances) +
                       heldBy(model.instanceMin) + heldBy(model.instanceMax) + heldBy(model.chunk) +
                       heldBy(model.name));
    }
    tally.addBytes(heldBy(scene.objects.models) + heldBy(scene.objects.undrawn));
    for (const MapMarkerBatch& batch : scene.markers.batches) {
        tally.addBytes(heldBy(batch.transforms) + heldBy(batch.markers));
    }
    tally.addBytes(heldBy(scene.picks) + heldBy(scene.tiles));
    return tally.bytes();
}

u64 privateBytesOf(const ModelScene& scene)
{
    Tally tally;
    for (const ModelPart& part : scene.parts) {
        tally.addMesh(part.mesh.get());
        tally.addImage(part.diffuse.get());
        tally.addLook(part.look);
        tally.addBytes(heldBy(part.skinMatrices));
    }
    tally.addBytes(heldBy(scene.parts) + heldBy(scene.worlds));
    return tally.bytes();
}

} // namespace th::render
