#include <th/core/byte_reader.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/animation_index.hpp>

#include <algorithm>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace th::project {

namespace {

/// The clips one pack file contributes, tracks still as plain bone names.
/// Both the fresh pass and the cache produce it, so the two paths stay
/// interchangeable.
struct FileClips
{
    struct Clip
    {
        std::string chunk;
        std::string name;
        std::vector<std::string> tracks;
    };
    std::vector<Clip> clips;
};

/// Reads every animation record of the pack. A pack or a record that fails to
/// read is logged and contributes nothing; the pack was fine when the catalog
/// scanned it, so this is a change on disk, not a reason to fail the index.
FileClips scanPack(PackCache& packs, const std::filesystem::path& file)
{
    FileClips out;
    Result<std::shared_ptr<const container::Pack>> pack = packs.open(file);
    if (!pack) {
        log::warning("animations", "{}: {}", file::toUtf8(file), pack.error().message);
        return out;
    }
    const geometry::GeometryLoader loader(**pack);
    for (const container::AssetRecord* record : loader.animations()) {
        Result<geometry::Animation> clip = loader.loadAnimation(record->chunk);
        if (!clip) {
            log::warning("animations", "{} {}: {}", file::toUtf8(file), record->chunk, clip.error().message);
            continue;
        }
        FileClips::Clip entry;
        entry.chunk = clip->chunk;
        entry.name = clip->name;
        entry.tracks.reserve(clip->tracks.size());
        for (const geometry::BoneTrack& track : clip->tracks) {
            entry.tracks.push_back(track.bone);
        }
        out.clips.push_back(std::move(entry));
    }
    return out;
}

constexpr u8 kCacheMagic[4] = {'T', 'H', 'A', 'I'};

struct CachedFile
{
    u64 size = 0;
    u64 mtime = 0;
    FileClips clips;
};

using CacheMap = std::unordered_map<std::string, CachedFile>;

/// Loads the cache written by a previous run. Damage of any kind answers with
/// an empty map: the caller then pays for a full pass, which is always correct.
bool readCache(const std::filesystem::path& path, CacheMap& out)
{
    Result<Bytes> raw = file::readAll(path);
    if (!raw) {
        return false;
    }
    CacheMap files;
    try {
        ByteReader r(*raw);
        for (const u8 c : kCacheMagic) {
            if (r.u8v() != c) {
                return false;
            }
        }
        if (r.u32v() != kAnimationIndexCacheVersion) {
            return false;
        }

        const u32 fileCount = r.u32v();
        for (u32 i = 0; i < fileCount; ++i) {
            std::string name = r.lengthString();
            CachedFile cached;
            cached.size = r.u64v();
            cached.mtime = r.u64v();
            const u32 clipCount = r.u32v();
            cached.clips.clips.reserve(std::min<size_t>(clipCount, 4096));
            for (u32 c = 0; c < clipCount; ++c) {
                FileClips::Clip clip;
                clip.chunk = r.lengthString();
                clip.name = r.lengthString();
                const u32 trackCount = r.u32v();
                clip.tracks.reserve(std::min<size_t>(trackCount, 4096));
                for (u32 t = 0; t < trackCount; ++t) {
                    clip.tracks.push_back(r.lengthString());
                }
                cached.clips.clips.push_back(std::move(clip));
            }
            files.emplace(std::move(name), std::move(cached));
        }
    } catch (const ReadError&) {
        return false;
    }
    out = std::move(files);
    return true;
}

/// Writes the cache through a temporary file so a run that dies halfway leaves
/// the previous cache intact instead of a half written one.
Status writeCache(const std::filesystem::path& path, const std::vector<const ContentFile*>& files,
                  const std::vector<FileClips>& scans)
{
    ByteWriter w;
    w.bytes(kCacheMagic, sizeof(kCacheMagic));
    w.u32v(kAnimationIndexCacheVersion);

    w.u32v(static_cast<u32>(files.size()));
    for (size_t i = 0; i < files.size(); ++i) {
        w.lengthString(file::toUtf8(files[i]->relative));
        w.u64v(files[i]->size);
        w.u64v(files[i]->mtime);
        w.u32v(static_cast<u32>(scans[i].clips.size()));
        for (const FileClips::Clip& clip : scans[i].clips) {
            w.lengthString(clip.chunk);
            w.lengthString(clip.name);
            w.u32v(static_cast<u32>(clip.tracks.size()));
            for (const std::string& track : clip.tracks) {
                w.lengthString(track);
            }
        }
    }

    if (Status s = file::ensureDirectory(path.parent_path()); !s) {
        return s;
    }
    std::filesystem::path temp = path;
    temp += ".tmp";
    if (Status s = file::writeAll(temp, w.buffer()); !s) {
        return s;
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return Error("cannot replace " + file::toUtf8(path) + ": " + ec.message());
    }
    return Status::success();
}

} // namespace

Result<AnimationIndex> AnimationIndex::build(const Catalog& catalog, PackCache& packs, const Progress& progress,
                                             const CancelToken* cancel)
{
    return buildImpl(catalog, packs, nullptr, progress, cancel);
}

Result<AnimationIndex> AnimationIndex::buildCached(const Catalog& catalog, PackCache& packs,
                                                   const std::filesystem::path& cacheFile, const Progress& progress,
                                                   const CancelToken* cancel)
{
    return buildImpl(catalog, packs, &cacheFile, progress, cancel);
}

Result<AnimationIndex> AnimationIndex::buildImpl(const Catalog& catalog, PackCache& packs,
                                                 const std::filesystem::path* cacheFile, const Progress& progress,
                                                 const CancelToken* cancel)
{
    // the content files whose packs hold animation records, sorted by path so
    // that a chunk stored by several packs is taken from the same one every
    // run - the pick ChunkIndex makes
    std::unordered_set<std::string> holders;
    for (const AssetEntry& entry : catalog.assets()) {
        if (entry.kind == AssetKind::Animation && !entry.chunk.empty()) {
            holders.insert(file::toUtf8(entry.file));
        }
    }
    std::vector<const ContentFile*> files;
    files.reserve(holders.size());
    for (const ContentFile& cf : catalog.files()) {
        if (holders.count(file::toUtf8(cf.path)) != 0) {
            files.push_back(&cf);
        }
    }
    std::sort(files.begin(), files.end(), [](const ContentFile* a, const ContentFile* b) { return a->path < b->path; });

    AnimationIndex index;
    CacheMap cache;
    if (cacheFile != nullptr) {
        index.m_cacheStats.loaded = readCache(*cacheFile, cache);
    }

    const size_t total = files.size();
    std::vector<FileClips> scans(total);
    for (size_t i = 0; i < total; ++i) {
        const ContentFile& cf = *files[i];
        if (cancel && cancel->cancelled()) {
            return Error("cancelled");
        }
        if (progress) {
            progress(i + 1, total, file::toUtf8(cf.relative));
        }

        // the stamp comes from the catalog's directory walk; a file whose size
        // and write time both still match cannot have changed since the cache
        // was written
        const auto hit = cache.find(file::toUtf8(cf.relative));
        if (hit != cache.end() && hit->second.size == cf.size && hit->second.mtime == cf.mtime && cf.mtime != 0) {
            scans[i] = std::move(hit->second.clips);
            ++index.m_cacheStats.reused;
        } else {
            scans[i] = scanPack(packs, cf.path);
            ++index.m_cacheStats.scanned;
        }
    }

    if (cacheFile != nullptr) {
        // nothing changed and nothing disappeared: the file on disk already holds this
        const bool cacheCurrent =
            index.m_cacheStats.loaded && index.m_cacheStats.scanned == 0 && cache.size() == index.m_cacheStats.reused;
        if (!cacheCurrent) {
            if (Status s = writeCache(*cacheFile, files, scans); !s) {
                log::warning("animations", "index cache: {}", s.error().message);
            }
        }
    }

    index.m_files.reserve(total);
    for (const ContentFile* cf : files) {
        index.m_files.push_back(cf->path);
    }
    std::unordered_set<std::string> seen;
    for (size_t i = 0; i < total; ++i) {
        for (FileClips::Clip& clip : scans[i].clips) {
            ++index.m_recordCount;
            if (!seen.insert(clip.chunk).second) {
                continue; // a copy of a chunk an earlier pack already provided
            }
            AnimationSignature sig;
            sig.chunk = std::move(clip.chunk);
            sig.name = std::move(clip.name);
            sig.file = static_cast<u32>(i);
            sig.tracks.reserve(clip.tracks.size());
            for (std::string& track : clip.tracks) {
                const auto known = index.m_nameIndex.find(track);
                if (known != index.m_nameIndex.end()) {
                    sig.tracks.push_back(known->second);
                } else {
                    const u32 id = static_cast<u32>(index.m_names.size());
                    index.m_nameIndex.emplace(track, id);
                    index.m_names.push_back(std::move(track));
                    sig.tracks.push_back(id);
                }
            }
            index.m_clips.push_back(std::move(sig));
        }
    }

    log::info("animations", "{} clips of {} records in {} packs, {} bone names", index.m_clips.size(),
              index.m_recordCount, total, index.m_names.size());
    return index;
}

std::vector<AnimationMatch> AnimationIndex::match(const geometry::Skeleton& skeleton, f32 minShare, u32 minTracks,
                                                  size_t limit) const
{
    // bind() looks bones up by exact name, so a hit here is a track bind()
    // will drive
    std::vector<u8> known(m_names.size(), 0);
    for (const geometry::Bone& bone : skeleton.bones) {
        const auto hit = m_nameIndex.find(bone.name);
        if (hit != m_nameIndex.end()) {
            known[hit->second] = 1;
        }
    }

    std::vector<AnimationMatch> out;
    for (size_t i = 0; i < m_clips.size(); ++i) {
        const AnimationSignature& clip = m_clips[i];
        if (clip.tracks.empty()) {
            continue;
        }
        u32 matched = 0;
        for (const u32 track : clip.tracks) {
            matched += known[track];
        }
        const f32 share = static_cast<f32>(matched) / static_cast<f32>(clip.tracks.size());
        if (matched >= minTracks && share >= minShare) {
            out.push_back({i, matched, static_cast<u32>(clip.tracks.size()), share});
        }
    }
    std::sort(out.begin(), out.end(), [this](const AnimationMatch& a, const AnimationMatch& b) {
        if (a.share != b.share) {
            return a.share > b.share;
        }
        return m_clips[a.clip].chunk < m_clips[b.clip].chunk;
    });
    if (out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

} // namespace th::project
