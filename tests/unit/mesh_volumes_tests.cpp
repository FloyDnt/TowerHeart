// The box array of mesh field 50 against the models that carry it. The boxes
// bound neither the mesh they sit on nor its model as stored, so the question
// is whether they bound the model once its parts are posed the way the viewer
// draws them: a rigid part hangs on a bone and its vertices are stored in the
// space of that bone.
#include <th/core/content_root.hpp>
#include <th/geometry/material_class.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/render/model_scene.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Is the point inside the box, with a tolerance of a thousandth of the half
/// size plus a millimetre of the game unit?
bool holds(const geometry::Obb& box, const glm::vec3& p)
{
    const glm::vec3 d = p - glm::vec3(box.center.x, box.center.y, box.center.z);
    const f32 half[3] = {box.halfSize.x, box.halfSize.y, box.halfSize.z};
    for (int a = 0; a < 3; ++a) {
        const f32 along = glm::dot(d, glm::vec3(box.axes[a].x, box.axes[a].y, box.axes[a].z));
        if (std::abs(along) > half[a] * 1.001f + 0.001f) {
            return false;
        }
    }
    return true;
}

/// The vertices of a part where the viewer draws them: through its palette
/// when it has one, else through its transform.
std::vector<glm::vec3> posedVertices(const render::ModelPart& part)
{
    std::vector<glm::vec3> out;
    if (!part.mesh) {
        return out;
    }
    out.reserve(part.mesh->vertices.size());
    for (const geometry::Vertex& v : part.mesh->vertices) {
        const glm::vec4 p(v.position.x, v.position.y, v.position.z, 1.0f);
        if (!part.skinMatrices.empty() && part.mesh->inverseBind.empty()) {
            out.emplace_back(part.skinMatrices.front() * p);
        } else if (!part.skinMatrices.empty()) {
            glm::vec4 sum(0.0f);
            for (int k = 0; k < 4; ++k) {
                const f32 w = v.boneWeight[k];
                if (w <= 0.0f) {
                    continue;
                }
                const size_t bone = v.boneIndex[k];
                if (bone < part.skinMatrices.size()) {
                    sum += w * (part.skinMatrices[bone] * p);
                }
            }
            out.emplace_back(sum);
        } else {
            out.emplace_back(part.transform * p);
        }
    }
    return out;
}

} // namespace

TEST_CASE("the boxes of field 50 against the posed models that carry them", "[.sweep][model][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const ContentRoot content(root);
    REQUIRE(content.valid());
    const Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache packs;
    const project::InstallationPacks source(index, packs);

    size_t models = 0;
    size_t carriers = 0;
    std::map<std::string, size_t> shareOfPosed;  // share of posed vertices of the model inside the union
    std::map<std::string, size_t> shareOfStored; // the same for the vertices as stored
    std::map<std::string, size_t> emptyBoxes;
    std::map<size_t, size_t> carriersPerModel;
    std::map<std::string, size_t> carrierSlot; // which slot carries the boxes
    std::vector<std::string> examples;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        const Result<std::shared_ptr<const container::Pack>> pack = packs.open(f.path);
        REQUIRE(pack);
        const geometry::GeometryLoader loader(**pack, &source);
        for (const container::AssetRecord* record : loader.models()) {
            Result<render::ModelScene> built = render::loadModelScene(**pack, record->chunk, &source);
            if (!built) {
                continue;
            }
            std::vector<const geometry::Obb*> boxes;
            size_t carrying = 0;
            for (size_t i = 0; i < built->parts.size(); ++i) {
                const render::ModelPart& part = built->parts[i];
                if (part.mesh && !part.mesh->boxes.empty()) {
                    ++carrying;
                    carrierSlot[i == 0 ? "first slot" : "later slot"] += 1;
                    for (const geometry::Obb& box : part.mesh->boxes) {
                        boxes.push_back(&box);
                    }
                }
            }
            if (boxes.empty()) {
                continue;
            }
            ++models;
            carriers += carrying;
            ++carriersPerModel[carrying];
            size_t posedIn = 0;
            size_t posedAll = 0;
            size_t storedIn = 0;
            std::vector<size_t> hits(boxes.size(), 0);
            for (const render::ModelPart& part : built->parts) {
                if (!part.mesh) {
                    continue;
                }
                const std::vector<glm::vec3> posed = posedVertices(part);
                for (size_t v = 0; v < posed.size(); ++v) {
                    ++posedAll;
                    bool inside = false;
                    for (size_t b = 0; b < boxes.size(); ++b) {
                        if (holds(*boxes[b], posed[v])) {
                            inside = true;
                            ++hits[b];
                        }
                    }
                    posedIn += inside ? 1 : 0;
                    const Vec3& s = part.mesh->vertices[v].position;
                    const glm::vec3 stored(s.x, s.y, s.z);
                    bool storedInside = false;
                    for (const geometry::Obb* box : boxes) {
                        storedInside = storedInside || holds(*box, stored);
                    }
                    storedIn += storedInside ? 1 : 0;
                }
            }
            const auto bucket = [](size_t in, size_t all) {
                if (all == 0) {
                    return std::string("no vertices");
                }
                const double share = static_cast<double>(in) / static_cast<double>(all);
                return share >= 0.999 ? std::string("all")
                       : share >= 0.9 ? std::string(">= 90%")
                       : share >= 0.5 ? std::string(">= 50%")
                                      : std::string("< 50%");
            };
            shareOfPosed[bucket(posedIn, posedAll)] += 1;
            shareOfStored[bucket(storedIn, posedAll)] += 1;
            size_t empties = 0;
            for (const size_t h : hits) {
                empties += h == 0 ? 1 : 0;
            }
            emptyBoxes[empties == 0 ? "every box holds a vertex" : "a box holds none"] += 1;
            if (posedIn < posedAll && examples.size() < 12) {
                examples.push_back(record->chunk + " " + built->model.name + ": posed " + std::to_string(posedIn) +
                                   " of " + std::to_string(posedAll) + ", boxes " + std::to_string(boxes.size()) +
                                   ", empty " + std::to_string(empties) + ", parts " +
                                   std::to_string(built->parts.size()));
            }
        }
    }
    for (const std::string& e : examples) {
        INFO(e);
    }
    // one mesh of a model carries the boxes as a rule, the first slot on
    // most; the boxes then bound neither the parts as stored nor as posed:
    // every posed vertex of the model inside the union on 479 models of
    // 3 916, fewer than half of them on 1 819. Whatever the boxes stand for,
    // they are not bounds of the geometry.
    CHECK(models == 3916);
    CHECK(carriers == 3980);
    CHECK(carriersPerModel[1] == 3863);
    CHECK(carrierSlot["first slot"] == 3212);
    CHECK(carrierSlot["later slot"] == 768);
    CHECK(shareOfPosed["all"] == 479);
    CHECK(shareOfPosed[">= 90%"] == 193);
    CHECK(shareOfPosed["< 50%"] == 1819);
    CHECK(shareOfStored["all"] == 472);
    CHECK(emptyBoxes["every box holds a vertex"] == 3644);
    CHECK(emptyBoxes["a box holds none"] == 272);
}
