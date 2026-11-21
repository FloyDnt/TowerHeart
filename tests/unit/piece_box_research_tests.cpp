// Research of structures-3 ([.sweep]): the entities of the 37 maps whose
// position lies outside the box of what they draw (the box a pick takes,
// without the helper boxes beside other parts), how far, and the placed models
// whose helper box stands out of the rest of them.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/model_scene.hpp>

#include <glm/glm.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>

using namespace th;
using namespace th::test;

namespace {

/// How far the origin of a model lies outside its box, in the units of the
/// model; 0 inside or on it.
float originOutside(const glm::vec3& lo, const glm::vec3& hi)
{
    return glm::length(glm::max(lo, glm::vec3(0.0f)) + glm::max(-hi, glm::vec3(0.0f)));
}

bool holds(const render::MapModel& model, const render::MapModelPart& part)
{
    constexpr float kMargin = 1e-3f;
    return glm::all(glm::greaterThanEqual(part.boundsMin, model.boundsMin - kMargin)) &&
           glm::all(glm::lessThanEqual(part.boundsMax, model.boundsMax + kMargin));
}

/// A helper box beside other parts that a corner of sticks out of them.
bool helperStandsOut(const render::MapModel& model)
{
    for (const render::MapModelPart& part : model.parts) {
        if (model.parts.size() > 1 && part.mesh && render::isHelperBox(*part.mesh) && !holds(model, part)) {
            return true;
        }
    }
    return false;
}

struct BoxCounts
{
    std::map<std::string, size_t> counts;
    std::map<std::string, size_t> farByMap; // beyond the radius of the box
    std::set<std::string> outOnTower;       // models whose helper box stands out
};

void countMap(const std::string& name, const render::MapObjects& objects, BoxCounts& out)
{
    for (const render::MapModel& model : objects.models) {
        const float outside = originOutside(model.boundsMin, model.boundsMax);
        const float radius = 0.5f * glm::length(model.boundsMax - model.boundsMin);
        const bool standsOut = helperStandsOut(model);
        if (standsOut && name == "Tower.omp") {
            out.outOnTower.insert(model.name);
        }
        for (const render::MapInstance& instance : model.instances) {
            const float d = outside * instance.scale;
            ++out.counts["instances"];
            out.counts["outside"] += outside > 1e-3f ? 1 : 0;
            out.counts["beyond 0.1"] += d > 0.1f ? 1 : 0;
            out.counts["beyond 1"] += d > 1.0f ? 1 : 0;
            out.counts["beyond 10"] += d > 10.0f ? 1 : 0;
            out.counts["helper box out"] += standsOut ? 1 : 0;
            if (outside > radius) {
                ++out.counts["beyond the radius"];
                ++out.counts["beyond the radius, family " + std::to_string(static_cast<int>(instance.family))];
                ++out.farByMap[name];
            }
        }
    }
}

} // namespace

TEST_CASE("research: positions outside the box of what an entity draws", "[research][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const map::TemplateIndex* index = TemplateFixture::instance().index();
    REQUIRE(index != nullptr);
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    BoxCounts out;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(cf.path);
        REQUIRE(m);
        CachePacks opener(installation->packs);
        render::MapObjectOptions options;
        options.source = installation->source.get();
        options.helperBoxes = true; // the boxes are counted, so they are kept
        countMap(file::toUtf8(cf.relative.filename()), render::buildMapObjects(*m, *index, opener, options), out);
    }
    std::map<std::string, size_t>& counts = out.counts;
    // 88 201 before the props read their states: the cage of the jewel draws
    // nothing while no stage sets it
    CHECK(counts["instances"] == 88'200);
    // outside at all: a sixth, most of them within a unit of their box (a
    // piece whose position is a corner of its block, a model a hair above its
    // foot); farther from the box than its radius 417, 131 of them on the
    // Tower, whose pieces keep one origin for the building
    CHECK(counts["outside"] == 14'795);
    CHECK(counts["beyond 0.1"] == 10'519);
    CHECK(counts["beyond 1"] == 3'721);
    CHECK(counts["beyond 10"] == 134);
    CHECK(counts["beyond the radius"] == 417);
    CHECK(counts["beyond the radius, family 80"] == 145);
    CHECK(counts["beyond the radius, family 70"] == 241);
    CHECK(counts["beyond the radius, family 64"] == 30);
    CHECK(counts["beyond the radius, family 48"] == 1);
    CHECK(out.farByMap["Tower.omp"] == 131);
    // the helper box stands out of the rest of the model on 320 placed copies
    // (as the census of the helper boxes counts them), 77 on the Tower
    CHECK(counts["helper box out"] == 320);
    CHECK(out.outOnTower.count("ThroneRoom_ThroneBroken_025") == 1);
    CHECK(out.outOnTower.count("Tower_Exterior_HullArea1Broken_004") == 1);
    CHECK(out.outOnTower.count("roseVases0") == 1);
}
