// The blocks a mesh record carries beside its geometry, read over the whole
// installation in one pass: the triangle hierarchy of element 15, the local
// nodes of element 13, the box array of field 50 and the sphere of field 51.
// Each number here is a fact of the files measured by the bench scripts of
// the task and pinned by this test.
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Largest distance a point of `points` sits outside the box, in game units;
/// zero or below when every point is inside.
f32 excessOf(const geometry::Obb& box, const std::vector<geometry::Vertex>& vertices, const std::vector<u32>& points)
{
    f32 worst = -1e30f;
    const f32 half[3] = {box.halfSize.x, box.halfSize.y, box.halfSize.z};
    for (const u32 index : points) {
        const Vec3& p = vertices[index].position;
        const f32 dx = p.x - box.center.x;
        const f32 dy = p.y - box.center.y;
        const f32 dz = p.z - box.center.z;
        for (int a = 0; a < 3; ++a) {
            const f32 along = std::abs(dx * box.axes[a].x + dy * box.axes[a].y + dz * box.axes[a].z);
            worst = std::max(worst, along - half[a]);
        }
    }
    return worst;
}

bool sameBox(const geometry::Obb& a, const geometry::Obb& b)
{
    const auto near = [](const Vec3& u, const Vec3& v) {
        return std::abs(u.x - v.x) < 1e-4f && std::abs(u.y - v.y) < 1e-4f && std::abs(u.z - v.z) < 1e-4f;
    };
    return near(a.center, b.center) && near(a.halfSize, b.halfSize) && near(a.axes[0], b.axes[0]) &&
           near(a.axes[1], b.axes[1]) && near(a.axes[2], b.axes[2]);
}

/// Every axis of the box is one of the axes of the vertex space, in any order
/// and either way round.
bool axisAligned(const geometry::Obb& box)
{
    for (int a = 0; a < 3; ++a) {
        const f32 v[3] = {std::abs(box.axes[a].x), std::abs(box.axes[a].y), std::abs(box.axes[a].z)};
        int ones = 0;
        for (const f32 c : v) {
            if (std::abs(c - 1.0f) < 1e-5f) {
                ++ones;
            } else if (c > 1e-5f) {
                return false;
            }
        }
        if (ones != 1) {
            return false;
        }
    }
    return true;
}

bool isParticleCard(const std::string& name)
{
    std::string upper = name;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return std::toupper(c); });
    return upper.find("PARTICLE") != std::string::npos;
}

/// Are the values exactly 0 .. n-1?
bool exactly(const std::set<i32>& values, size_t n)
{
    if (values.size() != n) {
        return false;
    }
    i32 expected = 0;
    for (const i32 v : values) {
        if (v != expected++) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("the hierarchy, the local nodes and the boxes of every mesh of the installation read as the files "
          "say",
          "[geometry][bvh][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    // element 15
    size_t meshes = 0;
    size_t without = 0;
    size_t fullBinary = 0;
    size_t childrenFollow = 0;
    size_t partition = 0;
    size_t rootIsBox = 0;
    size_t oriented = 0;
    size_t aligned = 0;
    size_t identity = 0;
    size_t leavesHold = 0;    // every leaf holds its triangles within a thousandth of the diagonal
    size_t nodesHold = 0;     // every inner node holds every triangle below it the same way
    size_t contiguous = 0;    // both subtrees of every inner node cover adjacent ranges
    size_t particlesWith = 0; // *_PARTICLE meshes with a hierarchy
    size_t particles = 0;
    std::map<u32, size_t> depths;
    size_t maxLeaf = 0;
    std::vector<std::string> failing;

    // element 13
    size_t withNodes = 0;
    size_t bindIndexed = 0;   // the bind matrix indices of the nodes are exactly 0 .. M-1
    size_t boxIndexed = 0;    // the bone box indices are exactly 0 .. K-1
    size_t treeOk = 0;        // parent, sibling and child agree on every node
    size_t rootOfMesh = 0;    // 13.20 names a root
    size_t attachInRange = 0; // 13.23 names a node
    size_t fewerBoxes = 0;    // skinned meshes with fewer bone boxes than matrices
    std::set<i32> flags;

    // fields 50 and 51
    size_t carriers = 0;
    size_t rigidCarriers = 0;
    size_t sphereFromFirst = 0; // field 51 is the sphere of the first box
    size_t holdsOwn = 0;        // the union of the boxes holds every vertex of the carrier
    std::map<size_t, size_t> boxCounts;
    size_t boxes = 0;
    size_t sphereZero = 0;   // field 51 all zeros
    size_t sphereFiller = 0; // field 51 the 0xED filler, a negative radius

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        const geometry::GeometryLoader loader(*pack);
        for (const container::AssetRecord* record : loader.meshes()) {
            Result<geometry::Mesh> result = loader.loadMesh(record->chunk);
            REQUIRE(result);
            const geometry::Mesh& mesh = *result;
            ++meshes;
            const bool particle = isParticleCard(mesh.name);
            particles += particle ? 1 : 0;

            if (!mesh.bvh.empty()) {
                particlesWith += particle ? 1 : 0;
                const geometry::TriangleBvh& bvh = mesh.bvh;
                const size_t leaves = bvh.leafCount();
                fullBinary += bvh.nodes.size() == 2 * leaves - 1 ? 1 : 0;
                depths[bvh.depth()] += 1;

                bool follow = true;
                std::vector<std::pair<u32, u32>> ranges;
                for (size_t i = 0; i < bvh.nodes.size(); ++i) {
                    const geometry::BvhNode& node = bvh.nodes[i];
                    if (node.leaf()) {
                        ranges.emplace_back(node.start(), node.count());
                        maxLeaf = std::max<size_t>(maxLeaf, node.count());
                    } else if (node.left() <= i || node.right() <= i) {
                        follow = false;
                    }
                }
                childrenFollow += follow ? 1 : 0;
                std::sort(ranges.begin(), ranges.end());
                u32 cursor = 0;
                bool parts = true;
                for (const auto& [start, count] : ranges) {
                    parts = parts && start == cursor;
                    cursor += count;
                }
                partition += parts && cursor == bvh.order.size() ? 1 : 0;

                rootIsBox += sameBox(bvh.nodes.front().box, mesh.bounds) ? 1 : 0;
                size_t alignedNodes = 0;
                for (const geometry::BvhNode& node : bvh.nodes) {
                    alignedNodes += axisAligned(node.box) ? 1 : 0;
                }
                oriented += alignedNodes == 0 ? 1 : 0;
                aligned += alignedNodes == bvh.nodes.size() ? 1 : 0;
                bool same = true;
                for (size_t i = 0; i < bvh.order.size(); ++i) {
                    same = same && bvh.order[i] == i;
                }
                identity += same ? 1 : 0;

                // the triangles below every node, by a walk that settles the
                // children before their parent; then the containment of each
                std::vector<std::pair<u32, u32>> span(bvh.nodes.size());
                bool adjacent = true;
                for (size_t i = bvh.nodes.size(); i-- > 0;) {
                    const geometry::BvhNode& node = bvh.nodes[i];
                    if (node.leaf()) {
                        span[i] = {node.start(), node.start() + node.count()};
                    } else {
                        const auto& a = span[node.left()];
                        const auto& b = span[node.right()];
                        adjacent = adjacent && (a.second == b.first || b.second == a.first);
                        span[i] = {std::min(a.first, b.first), std::max(a.second, b.second)};
                    }
                }
                contiguous += adjacent ? 1 : 0;
                const f32 diagonal = 2.0f * std::sqrt(mesh.bounds.halfSize.x * mesh.bounds.halfSize.x +
                                                      mesh.bounds.halfSize.y * mesh.bounds.halfSize.y +
                                                      mesh.bounds.halfSize.z * mesh.bounds.halfSize.z);
                const f32 allowed = std::max(1e-3f * diagonal, 1e-4f);
                bool leavesOk = true;
                bool nodesOk = true;
                std::vector<u32> points;
                for (size_t i = 0; i < bvh.nodes.size(); ++i) {
                    points.clear();
                    for (u32 t = span[i].first; t < span[i].second; ++t) {
                        const u32 triangle = bvh.order[t];
                        points.push_back(mesh.indices[triangle * 3]);
                        points.push_back(mesh.indices[triangle * 3 + 1]);
                        points.push_back(mesh.indices[triangle * 3 + 2]);
                    }
                    const bool ok = excessOf(bvh.nodes[i].box, mesh.vertices, points) <= allowed;
                    if (bvh.nodes[i].leaf()) {
                        leavesOk = leavesOk && ok;
                    } else {
                        nodesOk = nodesOk && ok;
                    }
                }
                leavesHold += leavesOk ? 1 : 0;
                nodesHold += nodesOk ? 1 : 0;
                if (!leavesOk && failing.size() < 8) {
                    failing.push_back(record->chunk + " " + mesh.name);
                }
            } else {
                ++without;
            }

            if (!mesh.inverseBind.empty() && mesh.boneBoxes.size() < mesh.inverseBind.size()) {
                ++fewerBoxes;
            }
            if (!mesh.localNodes.empty()) {
                ++withNodes;
                const i32 count = static_cast<i32>(mesh.localNodes.size());
                std::set<i32> bind;
                std::set<i32> boneBoxes;
                bool ok = true;
                for (i32 i = 0; i < count; ++i) {
                    const geometry::LocalNode& node = mesh.localNodes[i];
                    flags.insert(node.flag());
                    if (node.bindMatrix() >= 0) {
                        bind.insert(node.bindMatrix());
                    }
                    if (node.boneBox() >= 0) {
                        boneBoxes.insert(node.boneBox());
                    }
                    const i32 child = node.firstChild();
                    const i32 sibling = node.nextSibling();
                    const i32 parent = node.parent();
                    if (child >= 0 && (child >= count || mesh.localNodes[child].parent() != i)) {
                        ok = false;
                    }
                    if (sibling >= 0 && (sibling >= count || mesh.localNodes[sibling].parent() != parent)) {
                        ok = false;
                    }
                    if (parent >= count) {
                        ok = false;
                    } else if (parent >= 0) {
                        // the node sits in the child chain of its parent
                        i32 walk = mesh.localNodes[parent].firstChild();
                        bool found = false;
                        for (i32 steps = 0; walk >= 0 && walk < count && steps < count; ++steps) {
                            if (walk == i) {
                                found = true;
                                break;
                            }
                            walk = mesh.localNodes[walk].nextSibling();
                        }
                        ok = ok && found;
                    }
                }
                treeOk += ok ? 1 : 0;
                bindIndexed += exactly(bind, mesh.inverseBind.size()) ? 1 : 0;
                boxIndexed += exactly(boneBoxes, mesh.boneBoxes.size()) ? 1 : 0;
                rootOfMesh += mesh.localNodeOfMesh >= 0 && mesh.localNodeOfMesh < count &&
                                      mesh.localNodes[mesh.localNodeOfMesh].parent() < 0
                                  ? 1
                                  : 0;
                attachInRange += mesh.localAttachNode >= 0 && mesh.localAttachNode < count ? 1 : 0;
            }

            const geometry::Sphere& sphere = mesh.boundingSphere;
            if (mesh.boxes.empty()) {
                if (sphere.radius < 0.0f) {
                    ++sphereFiller;
                } else if (sphere.radius == 0.0f && sphere.center.x == 0.0f && sphere.center.y == 0.0f &&
                           sphere.center.z == 0.0f) {
                    ++sphereZero;
                }
                continue;
            }
            ++carriers;
            rigidCarriers += mesh.skinned ? 0 : 1;
            ++boxCounts[mesh.boxes.size()];
            boxes += mesh.boxes.size();
            const geometry::Obb& first = mesh.boxes.front();
            const f32 radius = std::sqrt(first.halfSize.x * first.halfSize.x + first.halfSize.y * first.halfSize.y +
                                         first.halfSize.z * first.halfSize.z);
            if (std::abs(sphere.center.x - first.center.x) < 1e-3f &&
                std::abs(sphere.center.y - first.center.y) < 1e-3f &&
                std::abs(sphere.center.z - first.center.z) < 1e-3f && std::abs(sphere.radius - radius) < 1e-3f) {
                ++sphereFromFirst;
            }
            bool all = true;
            std::vector<u32> one(1);
            for (u32 v = 0; v < mesh.vertices.size() && all; ++v) {
                one[0] = v;
                bool inside = false;
                for (const geometry::Obb& box : mesh.boxes) {
                    inside = inside || excessOf(box, mesh.vertices, one) <= 1e-3f;
                }
                all = inside;
            }
            holdsOwn += all ? 1 : 0;
        }
    }

    CHECK(meshes == 26666);
    // one mesh of the game holds an empty element 15
    CHECK(without == 1);
    const size_t withBvh = meshes - without;
    CHECK(fullBinary == withBvh);
    CHECK(childrenFollow == withBvh);
    CHECK(partition == withBvh);
    CHECK(contiguous == withBvh);
    // the root is the box of element 14 on all but the meshes whose box does
    // not hold their vertices either (particle cards and the like)
    CHECK(rootIsBox == 26514);
    // the boxes are oriented: on 23 530 meshes no node is aligned with the
    // axes of the vertex space, on 893 every node is
    CHECK(oriented == 23530);
    CHECK(aligned == 893);
    // the order is the identity on 4 245 meshes, 4 098 of them a lone leaf
    CHECK(identity == 4245);
    CHECK(depths[0] == 4098);
    CHECK(depths.rbegin()->first == 27);
    CHECK(maxLeaf == 420);
    // the boxes hold what they say they hold within a thousandth of the
    // diagonal of the mesh: every leaf on 26 620 meshes, every inner node on
    // 26 477; the rest are Tower pieces and gibs whose boxes are off by up to
    // 1.7 units
    CHECK(leavesHold == 26620);
    CHECK(nodesHold == 26477);
    // every leaf card of a tree crown carries one too: the hierarchy is built
    // for every mesh, so its purpose cannot be read off which meshes have it
    CHECK(particles == 153);
    CHECK(particlesWith == 153);
    for (const std::string& name : failing) {
        INFO(name);
    }

    CHECK(withNodes == 2124);
    CHECK(bindIndexed == 2124);
    CHECK(boxIndexed == 2124);
    CHECK(treeOk == 2124);
    CHECK(rootOfMesh == 2124);
    // six meshes carry no 13.23 at all
    CHECK(attachInRange == 2118);
    CHECK(fewerBoxes == 382);
    CHECK(flags == std::set<i32>{0, 1});

    CHECK(carriers == 3832);
    CHECK(rigidCarriers == 3831);
    CHECK(boxes == 11272);
    CHECK(boxCounts[1] == 1901);
    CHECK(boxCounts[2] == 648);
    CHECK(boxCounts.rbegin()->first == 132);
    // the sphere of field 51 is the sphere of the first box on about half of
    // the carriers and a value of its own on the rest; a mesh without boxes
    // carries zeros or the 0xED filler, never a sphere
    CHECK(sphereFromFirst == 1874);
    CHECK(sphereZero == 17735);
    CHECK(sphereFiller == 5099);
    // the union of the boxes holds every vertex of the carrier on 783 meshes
    // only: the boxes are volumes of the model, not bounds of the mesh
    CHECK(holdsOwn == 783);
}
