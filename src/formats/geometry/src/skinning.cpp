#include <th/geometry/model.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

namespace th::geometry {

namespace {

/// Rotation matrix of a quaternion in row-vector form (the transpose of the
/// column form) with the translation in the last row, the composition the
/// bone records use for their rest matrix.
Mat4 compose(const Quat& q, const Vec3& t)
{
    Mat4 m;
    m.at(0, 0) = 1 - 2 * (q.y * q.y + q.z * q.z);
    m.at(0, 1) = 2 * (q.x * q.y + q.z * q.w);
    m.at(0, 2) = 2 * (q.x * q.z - q.y * q.w);
    m.at(1, 0) = 2 * (q.x * q.y - q.z * q.w);
    m.at(1, 1) = 1 - 2 * (q.x * q.x + q.z * q.z);
    m.at(1, 2) = 2 * (q.y * q.z + q.x * q.w);
    m.at(2, 0) = 2 * (q.x * q.z + q.y * q.w);
    m.at(2, 1) = 2 * (q.y * q.z - q.x * q.w);
    m.at(2, 2) = 1 - 2 * (q.x * q.x + q.y * q.y);
    m.at(3, 0) = t.x;
    m.at(3, 1) = t.y;
    m.at(3, 2) = t.z;
    return m;
}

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
    Vec3 out;
    out.x = v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0) + m.at(3, 0);
    out.y = v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1) + m.at(3, 1);
    out.z = v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2) + m.at(3, 2);
    return out;
}

/// Rotation frames sit on the fps grid of the record even where the track
/// scale disagrees with it; the scale substitutes only on the records that
/// store no fps at all. A time past the last frame holds that frame.
Quat sampleRotation(const BoneTrack& track, const std::optional<f32>& fps, const Bone& bone, u64 timeUs)
{
    if (track.rotations.empty()) {
        return bone.rotation;
    }
    const f64 rate = fps ? static_cast<f64>(*fps) : static_cast<f64>(track.framesPerUs) * 1e6;
    const i64 last = static_cast<i64>(track.rotations.size()) - 1;
    i64 frame = rate > 0 ? std::llround(static_cast<f64>(timeUs) * rate / 1e6) : 0;
    frame = std::clamp<i64>(frame, 0, last);
    return track.rotations[static_cast<size_t>(frame)];
}

/// Sparse keys interpolate linearly; a lone key holds for the whole clip and
/// a track without keys keeps the rest translation of the bone.
Vec3 samplePosition(const BoneTrack& track, const Bone& bone, u64 timeUs)
{
    const std::vector<PositionKey>& keys = track.positions;
    if (keys.empty()) {
        return bone.translation;
    }
    if (keys.size() == 1 || timeUs <= keys.front().timeUs) {
        return keys.front().value;
    }
    if (timeUs >= keys.back().timeUs) {
        return keys.back().value;
    }
    size_t next = 1;
    while (keys[next].timeUs < timeUs) {
        ++next;
    }
    const PositionKey& a = keys[next - 1];
    const PositionKey& b = keys[next];
    const f32 span = static_cast<f32>(b.timeUs - a.timeUs);
    const f32 t = span > 0 ? static_cast<f32>(timeUs - a.timeUs) / span : 1.0f;
    Vec3 out;
    out.x = a.value.x + (b.value.x - a.value.x) * t;
    out.y = a.value.y + (b.value.y - a.value.y) * t;
    out.z = a.value.z + (b.value.z - a.value.z) * t;
    return out;
}

} // namespace

std::vector<Mat4> poseSkeleton(const Skeleton& skeleton, const Animation& animation,
                               const std::vector<int>& boneIndices, u64 timeUs)
{
    const size_t boneCount = skeleton.bones.size();
    std::vector<int> trackOf(boneCount, -1);
    const size_t trackCount = std::min(animation.tracks.size(), boneIndices.size());
    for (size_t t = 0; t < trackCount; ++t) {
        const int bone = boneIndices[t];
        if (bone >= 0 && static_cast<size_t>(bone) < boneCount) {
            trackOf[static_cast<size_t>(bone)] = static_cast<int>(t);
        }
    }

    // parents precede their children, so one pass composes the world chain
    std::vector<Mat4> worlds(boneCount);
    for (size_t i = 0; i < boneCount; ++i) {
        const Bone& bone = skeleton.bones[i];
        Mat4 local = bone.localRest;
        if (trackOf[i] >= 0) {
            const BoneTrack& track = animation.tracks[static_cast<size_t>(trackOf[i])];
            // a track with nothing in it leaves the rest matrix whole: the
            // quaternion of a bone is not unit on 14 bones of the game, where
            // only the matrix carries the baked scale
            if (!track.rotations.empty() || !track.positions.empty()) {
                local =
                    compose(sampleRotation(track, animation.fps, bone, timeUs), samplePosition(track, bone, timeUs));
            }
        }
        worlds[i] = bone.parent < 0 ? local : mul(local, worlds[static_cast<size_t>(bone.parent)]);
    }
    return worlds;
}

std::vector<Vec3> skinVertices(const Mesh& mesh, const Skeleton& skeleton, const std::vector<Mat4>& worlds)
{
    std::vector<Vec3> out;
    out.reserve(mesh.vertices.size());
    if (mesh.skinIds.empty()) {
        for (const Vertex& v : mesh.vertices) {
            out.push_back(v.position);
        }
        return out;
    }

    // skin id -> bone index, built once per mesh; every palette entry of the
    // game resolves, so a missing bone only leaves the world at identity
    std::unordered_map<i32, size_t> boneOf;
    boneOf.reserve(skeleton.bones.size());
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        if (skeleton.bones[i].skinId != -1) {
            boneOf.emplace(skeleton.bones[i].skinId, i);
        }
    }

    std::vector<Mat4> palette;
    palette.reserve(mesh.skinIds.size());
    for (size_t i = 0; i < mesh.skinIds.size(); ++i) {
        Mat4 world;
        const auto found = boneOf.find(mesh.skinIds[i]);
        if (found != boneOf.end() && found->second < worlds.size()) {
            world = worlds[found->second];
        }
        palette.push_back(i < mesh.inverseBind.size() ? mul(mesh.inverseBind[i], world) : world);
    }

    // a rigid mesh stores no weights: every vertex rides its one bone whole
    if (mesh.inverseBind.empty() && palette.size() == 1) {
        for (const Vertex& v : mesh.vertices) {
            out.push_back(transformPoint(v.position, palette[0]));
        }
        return out;
    }

    for (const Vertex& v : mesh.vertices) {
        Vec3 acc;
        for (size_t k = 0; k < 4; ++k) {
            const f32 weight = v.boneWeight[k];
            if (weight <= 0 || v.boneIndex[k] >= palette.size()) {
                continue;
            }
            const Vec3 p = transformPoint(v.position, palette[v.boneIndex[k]]);
            acc.x += weight * p.x;
            acc.y += weight * p.y;
            acc.z += weight * p.z;
        }
        out.push_back(acc);
    }
    return out;
}

} // namespace th::geometry
