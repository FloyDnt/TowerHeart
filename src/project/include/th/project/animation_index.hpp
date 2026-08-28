#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::project {

/// Layout version of the on-disk animation index cache. Bump it whenever the
/// cached records change shape; a cache written by any other version is
/// discarded.
inline constexpr u32 kAnimationIndexCacheVersion = 1;

/// A clip fits a skeleton when at least this share of its tracks find a bone
/// by name, at least kMatchMinTracks of them do, and the busiest skeleton gets
/// at most kMatchLimit candidates. The installation sets all three: every
/// human standard clip scores 0.771 or better on the peasant skeleton while
/// the best of them on the beetle reaches 0.111, so 0.7 splits the two with
/// room on both sides; some fifty door and elevator clips of one or two
/// generic track names score 100% on almost any skeleton until the floor of 3
/// matched tracks drops them; and the busiest skeleton of the game (PeasantA,
/// 227 candidates) fits the limit of 256 whole.
inline constexpr f32 kMatchMinShare = 0.7f;
inline constexpr u32 kMatchMinTracks = 3;
inline constexpr size_t kMatchLimit = 256;

/// One animation record of the installation, reduced to the bone names its
/// tracks drive. That list is what decides whether a skeleton can play the
/// clip: bind() matches tracks to bones by exact name, so the share of tracks
/// whose name a skeleton owns is the share bind() will drive.
struct AnimationSignature
{
    std::string chunk;       // "[HUMAN_STANDARD]ANIM\7", unique within the index
    std::string name;        // "Idle_Exhausted"
    u32 file = 0;            // index into files(): the pack the clip is read from
    std::vector<u32> tracks; // one entry per track, an index into boneNames()
};

/// How one clip scored against a skeleton.
struct AnimationMatch
{
    size_t clip = 0;  // index into clips()
    u32 matched = 0;  // tracks that found a bone by name
    u32 tracks = 0;   // tracks of the clip
    f32 share = 0.0f; // matched / tracks
};

/// The animations of one installation as bone-name signatures, so that a model
/// document can list the shared clips its skeleton is able to play without
/// touching a single pack. Built once per project and kept on disk next to the
/// catalog cache; scoring a skeleton against the loaded index costs
/// milliseconds.
class AnimationIndex
{
public:
    using Progress = Catalog::Progress;

    /// How much of the last buildCached() came out of the cache.
    struct CacheStats
    {
        bool loaded = false; // the cache file was present, current and readable
        size_t reused = 0;   // content files taken from the cache
        size_t scanned = 0;  // content files whose packs were read again
    };

    /// Reads every animation record the catalog lists and keeps the bone names
    /// of its tracks. A record that fails to parse is logged and skipped.
    [[nodiscard]] static Result<AnimationIndex>
    build(const Catalog& catalog, PackCache& packs, const Progress& progress = {}, const CancelToken* cancel = nullptr);

    /// Same result as build(), kept in `cacheFile` between runs. A pack whose
    /// size and modification time still match the cached ones is taken from
    /// the cache, the rest are read again and the cache is rewritten. A
    /// missing, outdated or damaged cache costs a full pass and nothing else.
    [[nodiscard]] static Result<AnimationIndex> buildCached(const Catalog& catalog, PackCache& packs,
                                                            const std::filesystem::path& cacheFile,
                                                            const Progress& progress = {},
                                                            const CancelToken* cancel = nullptr);

    /// Distinct animation chunks. A chunk that several packs store is indexed
    /// from the first of them by sorted path, the pick ChunkIndex makes.
    [[nodiscard]] const std::vector<AnimationSignature>& clips() const { return m_clips; }
    /// Every distinct track bone name of the installation.
    [[nodiscard]] const std::vector<std::string>& boneNames() const { return m_names; }
    /// The pack files the clips are read from, referenced by AnimationSignature::file.
    [[nodiscard]] const std::vector<std::filesystem::path>& files() const { return m_files; }
    /// Animation records the indexed files hold, duplicates included.
    [[nodiscard]] size_t recordCount() const { return m_recordCount; }
    [[nodiscard]] const CacheStats& cacheStats() const { return m_cacheStats; }

    /// Clips the skeleton can play: at least `minTracks` tracks find a bone by
    /// name and their share is at least `minShare`. Sorted by share, best
    /// first, ties by chunk so the order is stable; at most `limit` entries.
    [[nodiscard]] std::vector<AnimationMatch> match(const geometry::Skeleton& skeleton, f32 minShare = kMatchMinShare,
                                                    u32 minTracks = kMatchMinTracks, size_t limit = kMatchLimit) const;

private:
    [[nodiscard]] static Result<AnimationIndex> buildImpl(const Catalog& catalog, PackCache& packs,
                                                          const std::filesystem::path* cacheFile,
                                                          const Progress& progress, const CancelToken* cancel);

    std::vector<std::filesystem::path> m_files;
    std::vector<std::string> m_names;
    std::unordered_map<std::string, u32> m_nameIndex; // name -> index in m_names
    std::vector<AnimationSignature> m_clips;
    size_t m_recordCount = 0;
    CacheStats m_cacheStats;
};

} // namespace th::project
