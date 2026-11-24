// What a scene of a document holds: on the card by the objects its items
// share, in the memory of the process by the meshes, pictures and matrices of
// its CPU side. A kept scene is weighed by these against a budget.

#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/scene.hpp>

#include <unordered_set>

namespace th::render {
namespace {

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
        m_bytes += mesh->vertices.size() * sizeof(geometry::Vertex) + mesh->rawVertices.size() +
                   mesh->indices.size() * sizeof(u32) + mesh->inverseBind.size() * sizeof(Mat4) +
                   mesh->skinIds.size() * sizeof(i32);
    }

    void addImage(const image::Image* picture)
    {
        if (picture == nullptr || !m_seen.insert(picture).second) {
            return;
        }
        for (const image::MipLevel& level : picture->levels) {
            m_bytes += level.data.size();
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
        }
        tally.addBytes(model.transforms.size() * (sizeof(glm::mat4) + sizeof(MapInstance) + 2 * sizeof(glm::vec3)));
    }
    for (const MapMarkerBatch& batch : scene.markers.batches) {
        tally.addBytes(batch.transforms.size() * (sizeof(glm::mat4) + sizeof(MapMarker)));
    }
    tally.addBytes(scene.picks.size() * sizeof(MapPick));
    return tally.bytes();
}

u64 privateBytesOf(const ModelScene& scene)
{
    Tally tally;
    for (const ModelPart& part : scene.parts) {
        tally.addMesh(part.mesh.get());
        tally.addImage(part.diffuse.get());
        tally.addLook(part.look);
    }
    return tally.bytes();
}

} // namespace th::render
