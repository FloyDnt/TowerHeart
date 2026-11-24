#include "scene_keeper.hpp"

#include <th/core/file.hpp>

#include <algorithm>
#include <utility>

namespace th::app {

bool sourcesStand(const KeptSources& kept, const KeptSources& current)
{
    if (kept.file != current.file || kept.shape != current.shape || !sameSource(kept.document, current.document) ||
        kept.packs.size() != current.packs.size()) {
        return false;
    }
    for (size_t i = 0; i < kept.packs.size(); ++i) {
        if (!sameSource(kept.packs[i], current.packs[i])) {
            return false;
        }
    }
    return true;
}

KeptSources restamped(const KeptSources& kept, const project::PackCache& packs, Restamp now)
{
    KeptSources out;
    out.file = kept.file;
    const std::filesystem::path document = file::fromUtf8(kept.document.path);
    if (now.documentIsPack) {
        out.document = packs.stamp(document);
    } else {
        out.document = now.session ? project::bytesStamp(document, now.session) : project::fileStamp(document);
    }
    out.packs.reserve(kept.packs.size());
    for (const project::SourceStamp& pack : kept.packs) {
        out.packs.push_back(packs.stamp(file::fromUtf8(pack.path)));
    }
    out.packFiles = kept.packFiles;
    out.shape = std::move(now.shape);
    return out;
}

SceneKeeper::~SceneKeeper()
{
    clear();
}

void SceneKeeper::setBudget(const KeptBudget& budget)
{
    m_budget = budget;
    fit();
}

bool SceneKeeper::keep(KeptOffer offer, std::unique_ptr<KeptDocument> document)
{
    drop(offer.key);
    if (!document || (m_wanted && !m_wanted(offer.key)) || offer.cpuBytes > m_budget.processBytes ||
        m_budget.videoBytes == 0) {
        return false;
    }
    const std::string key = offer.key;
    Entry entry;
    entry.key = std::move(offer.key);
    entry.sources = std::move(offer.sources);
    entry.scene = offer.scene;
    entry.cpuBytes = offer.cpuBytes;
    entry.document = std::move(document);
    m_entries.push_back(std::move(entry));
    fit();
    return holds(key);
}

bool SceneKeeper::waitsForVideo(const void* scene) const
{
    return scene != nullptr && std::any_of(m_entries.begin(), m_entries.end(), [scene](const Entry& entry) {
               return entry.scene == scene && !entry.video;
           });
}

bool SceneKeeper::keepVideo(const void* scene, std::unique_ptr<KeptVideo> video, u64 bytes)
{
    const auto found = std::find_if(m_entries.begin(), m_entries.end(),
                                    [scene](const Entry& entry) { return entry.scene == scene && !entry.video; });
    if (scene == nullptr || found == m_entries.end() || !video) {
        return false; // the video side goes with `video` here
    }
    if (bytes > m_budget.videoBytes || processBytesOf(found->cpuBytes, bytes) > m_budget.processBytes) {
        // the card cannot hold it: the document goes with it, after it
        video.reset();
        erase(static_cast<size_t>(found - m_entries.begin()));
        return false;
    }
    const std::string key = found->key;
    found->video = std::move(video);
    found->videoBytes = bytes;
    fit();
    return holds(key);
}

std::unique_ptr<KeptDocument> SceneKeeper::take(const std::string& key, const SourcesNow& now)
{
    m_handover.reset();
    m_handoverScene = nullptr;
    const auto found =
        std::find_if(m_entries.begin(), m_entries.end(), [&key](const Entry& entry) { return entry.key == key; });
    if (found == m_entries.end()) {
        return nullptr;
    }
    if (!now || !sourcesStand(found->sources, now(found->sources))) {
        erase(static_cast<size_t>(found - m_entries.begin()));
        return nullptr;
    }
    std::unique_ptr<KeptDocument> document = std::move(found->document);
    m_handover = std::move(found->video);
    m_handoverScene = found->scene;
    m_entries.erase(found);
    return document;
}

std::unique_ptr<KeptVideo> SceneKeeper::takeVideo(const void* scene)
{
    if (scene == nullptr || scene != m_handoverScene) {
        return nullptr;
    }
    m_handoverScene = nullptr;
    return std::move(m_handover);
}

size_t SceneKeeper::dropFile(const std::string& file)
{
    size_t dropped = 0;
    for (size_t i = m_entries.size(); i-- > 0;) {
        const KeptSources& sources = m_entries[i].sources;
        const bool drew =
            std::find(sources.packFiles.begin(), sources.packFiles.end(), file) != sources.packFiles.end();
        if (sources.file == file || drew) {
            erase(i);
            ++dropped;
        }
    }
    return dropped;
}

bool SceneKeeper::drop(const std::string& key)
{
    for (size_t i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].key == key) {
            erase(i);
            return true;
        }
    }
    return false;
}

size_t SceneKeeper::dropUnwanted()
{
    size_t dropped = 0;
    for (size_t i = m_entries.size(); m_wanted && i-- > 0;) {
        if (!m_wanted(m_entries[i].key)) {
            erase(i);
            ++dropped;
        }
    }
    return dropped;
}

void SceneKeeper::clear()
{
    m_handover.reset();
    m_handoverScene = nullptr;
    while (!m_entries.empty()) {
        erase(m_entries.size() - 1);
    }
    while (releaseOne()) {
    }
}

void SceneKeeper::dropAllLater()
{
    m_handover.reset();
    m_handoverScene = nullptr;
    while (!m_entries.empty()) {
        erase(0);
    }
}

bool SceneKeeper::releaseOne()
{
    if (m_leaving.empty()) {
        return false;
    }
    // a side a call: the card first, as the video side may name objects the
    // document's scene describes; each side of a map takes up to 50 ms
    Entry& first = m_leaving.front();
    if (first.video) {
        first.video.reset();
        return true;
    }
    Entry entry = std::move(first);
    m_leaving.erase(m_leaving.begin());
    entry.document.reset();
    return !m_leaving.empty();
}

bool SceneKeeper::holds(const std::string& key) const
{
    return std::any_of(m_entries.begin(), m_entries.end(), [&key](const Entry& entry) { return entry.key == key; });
}

u64 SceneKeeper::processBytes() const
{
    u64 total = 0;
    for (const Entry& entry : m_entries) {
        total += processBytesOf(entry.cpuBytes, entry.videoBytes);
    }
    return total;
}

u64 SceneKeeper::videoBytes() const
{
    u64 total = 0;
    for (const Entry& entry : m_entries) {
        total += entry.videoBytes;
    }
    return total;
}

std::vector<KeptSummary> SceneKeeper::summary() const
{
    std::vector<KeptSummary> out;
    for (const Entry& entry : m_entries) {
        out.push_back(KeptSummary{entry.key, processBytesOf(entry.cpuBytes, entry.videoBytes), entry.videoBytes});
    }
    return out;
}

bool SceneKeeper::over() const
{
    return processBytes() > m_budget.processBytes || videoBytes() > m_budget.videoBytes;
}

void SceneKeeper::fit()
{
    while (!m_entries.empty() && over()) {
        erase(0);
    }
}

void SceneKeeper::erase(size_t index)
{
    // freed by releaseOne(), one scene an event: a map takes 10 to 50 ms, and
    // a step in a pack every kept map drew ends them all at once
    m_leaving.push_back(std::move(m_entries[index]));
    m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
    if (m_leaving.size() == 1 && m_release) {
        m_release();
    }
}

} // namespace th::app
