#include "kept_audit.hpp"

#include "app_context.hpp"
#include "edit_history.hpp"
#include "main_window.hpp"
#include "panels/inspector.hpp"
#include "perf_audit.hpp"
#include "viewport_widget.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/texture_edit.hpp>
#include <th/project/animation_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/playback.hpp>

#include <QAction>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QStackedWidget>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>
#include <unordered_map>
#include <utility>

namespace th::app {

namespace {

constexpr const char* kLog = "kept";

/// How far the audit moves an entity, in world units along x.
constexpr float kShift = 4.0f;

bool samePosition(const Vec3& a, const Vec3& b)
{
    return std::abs(a.x - b.x) < 0.01f && std::abs(a.y - b.y) < 0.01f && std::abs(a.z - b.z) < 0.01f;
}

std::string positionText(const Vec3& p)
{
    // hundredths: the log formatter writes no precision of its own
    const auto hundredths = [](float value) { return std::llround(static_cast<double>(value) * 100.0); };
    return str::format("{},{},{} (hundredths)", hundredths(p.x), hundredths(p.y), hundredths(p.z));
}

/// The identity of the scene the viewport holds; null when it holds none.
std::shared_ptr<const void> sceneHeld(const AppContext& context)
{
    if (context.mapScene()) {
        return context.mapScene();
    }
    return context.modelScene();
}

} // namespace

KeptAudit::KeptAudit(TimedApplication& app, AppContext& context, MainWindow& window)
    : QObject(&app), m_app(app), m_context(context), m_window(window), m_quiet(new QTimer(this))
{
    m_app.setStallThresholdMs(PerfAudit::kStallThresholdMs);
    m_quiet->setSingleShot(true);
    m_quiet->setInterval(kQuietMs);
    connect(m_quiet, &QTimer::timeout, this, &KeptAudit::next);
    connect(window.viewport(), &ViewportWidget::wholeFrameDrawn, m_quiet, qOverload<>(&QTimer::start));
    connect(&m_context, &AppContext::jobFinished, m_quiet, qOverload<>(&QTimer::start));
    connect(window.viewport(), &ViewportWidget::frameRateChanged, this, [this](double fps) { m_rate = fps; });
    QTimer::singleShot(kDeadlineMs, this, [this]() {
        fault("the run never went quiet");
        finish();
    });
    m_quiet->start();
}

void KeptAudit::next()
{
    if (m_context.viewportReading() || !m_context.catalog() || m_context.editBusy()) {
        m_quiet->start(); // a document, the catalog or an edit is still on its way
        return;
    }
    if (!m_started) {
        m_started = true;
        start();
    }
    if (m_next > 0) {
        checkStep();
    }
    while (m_next < m_steps.size() && m_skips.contains(m_steps[m_next].kase)) {
        ++m_next; // the rest of a case the documents cannot play
    }
    if (m_next == m_steps.size()) {
        finish();
        return;
    }
    const Step& step = m_steps[m_next++];
    if (step.kase != m_case) {
        m_case = step.kase;
        if (std::find(m_cases.begin(), m_cases.end(), m_case) == m_cases.end()) {
            m_cases.push_back(m_case);
        }
    }
    step.act();
    m_quiet->start();
}

void KeptAudit::add(const std::string& kase, std::function<void()> act)
{
    m_steps.push_back(Step{kase, std::move(act)});
}

void KeptAudit::fault(const std::string& what)
{
    m_faults[m_case.empty() ? std::string("the run") : m_case].push_back(what);
    if (std::find(m_cases.begin(), m_cases.end(), m_case) == m_cases.end()) {
        m_cases.push_back(m_case.empty() ? std::string("the run") : m_case);
    }
}

void KeptAudit::skip(const std::string& why)
{
    m_skips.emplace(m_case, why);
}

void KeptAudit::start()
{
    for (const DocumentTab& tab : m_window.m_tabs.tabs()) {
        const auto record = m_window.m_tabRecords.find(tab.id);
        if (record == m_window.m_tabRecords.end() || record->second.viewer != Viewer::Viewport) {
            continue;
        }
        const project::AssetEntry* entry = m_context.catalog()->find(record->second.ref);
        if (entry == nullptr) {
            continue;
        }
        Document document{record->second.ref, entry->kind == AssetKind::Map, {}};
        (document.map ? m_maps : m_models).push_back(m_documents.size());
        m_documents.push_back(std::move(document));
    }
    if (m_maps.size() < 2 || m_models.size() < 2) {
        fault(str::format("two maps and two models wanted in the strip, {} and {} found", m_maps.size(),
                          m_models.size()));
        return;
    }
    planWalk("the first walk");
    planModels();
    planUndo();
    planDiscard();
    planMapRead();
    planMapPictures(false);
    planMapPictures(true);
    planModelPictures(false);
    planModelPictures(true);
    planPreview();
    planKeysWhileRead();
    planClock();
    planWalk("the walk before the step in a pack");
    planStepInPack();
    planUndrawnPack();
    planWalk("the walk before the budget");
    planBudget();
    planWalk("the walk before the helper boxes");
    planHelperBoxes();
    planBoxesWhileRead(true);
    planBoxesWhileRead(false);
    planStepWhileRead();
    planAbsentPack();
    planCancelledRead();
    planClipPacks();
    planNoTabLeft();
    planWalk("the walk before the close");
}

void KeptAudit::closeWindow()
{
    m_case = "the close of the window with scenes kept";
    m_cases.push_back(m_case);
    discardOwnEdits(); // no question about unsaved edits
    const size_t kept = m_context.keptScenes().count();
    if (kept == 0) {
        fault("no scene kept to close the window with");
    }
    QElapsedTimer clock;
    clock.start();
    m_window.close();
    const qint64 ms = clock.elapsed();
    log::info(kLog, "{} kept scenes, the window closed in {} ms", kept, ms);
    if (ms >= PerfAudit::kStallThresholdMs) {
        fault(str::format("the close took {} ms", ms));
    }
}

void KeptAudit::finish()
{
    m_quiet->stop();
    if (m_window.isVisible()) {
        closeWindow();
    }
    size_t failed = 0;
    size_t skippedCases = 0;
    for (const std::string& kase : m_cases) {
        const std::vector<std::string>& faults = m_faults[kase];
        if (faults.empty()) {
            const auto skipped = m_skips.find(kase);
            if (skipped != m_skips.end()) {
                ++skippedCases;
                log::info(kLog, "{}: skipped: {}", kase, skipped->second);
            } else {
                log::info(kLog, "{}: ok", kase);
            }
            continue;
        }
        ++failed;
        std::string seen;
        for (const std::string& what : faults) {
            seen += (seen.empty() ? "" : "; ") + what;
        }
        log::info(kLog, "{}: FAULT {}", kase, seen);
    }
    const auto clipPacks = m_skips.find("the packs of the shared clips in the record of a model");
    log::info(kLog, "kept audit: {} cases, {} failed, {} skipped{}", m_cases.size(), failed, skippedCases,
              clipPacks != m_skips.end() ? "; the case of the clip packs skipped: " + clipPacks->second
                                         : std::string());
    m_app.setStallThresholdMs(0);
    QCoreApplication::exit(failed == 0 ? 0 : 1);
}

void KeptAudit::click(const AssetRef& ref)
{
    const std::vector<DocumentTab>& tabs = m_window.m_tabs.tabs();
    for (size_t place = 0; place < tabs.size(); ++place) {
        if (tabs[place].kind == TabKind::Asset && tabs[place].key == ref.toString()) {
            m_window.clickTab(place);
            return;
        }
    }
    fault("no tab of " + ref.name);
}

KeptAudit::Document* KeptAudit::documentOf(const AssetRef& ref)
{
    for (Document& document : m_documents) {
        if (document.ref == ref) {
            return &document;
        }
    }
    return nullptr;
}

void KeptAudit::checkStep()
{
    checkKeys();
    checkItems();
    // the record of the scene in view against what a read would be built from now
    const std::optional<std::uint64_t> front = m_window.m_tabs.front();
    const auto record = front ? m_window.m_tabRecords.find(*front) : m_window.m_tabRecords.end();
    if (record != m_window.m_tabRecords.end() && record->second.viewer == Viewer::Viewport &&
        !m_context.viewportSourcesStand()) {
        fault(record->second.ref.name + " in view, built from what a read would no longer be built from");
    }
    // what the document in front drew, for the cases that look for a pack
    if (const std::shared_ptr<render::MapScene>& scene = m_context.mapScene(); scene && m_context.mapRef()) {
        if (Document* document = documentOf(*m_context.mapRef())) {
            document->drawn.clear();
            for (const std::filesystem::path& file : scene->objects.pictureFiles) {
                document->drawn.insert(m_context.editKey(file));
            }
            if (!scene->terrain.pack.empty()) {
                document->drawn.insert(m_context.editKey(scene->terrain.pack));
            }
        }
    }
}

void KeptAudit::checkKeys()
{
    for (const KeptSummary& kept : m_context.keptScenes().summary()) {
        if (m_window.m_tabs.find(TabKind::Asset, kept.key) == nullptr && m_tabless.insert(kept.key).second) {
            fault("a scene kept for " + kept.key + ", which no tab shows");
        }
    }
}

void KeptAudit::checkItems()
{
    const std::shared_ptr<const void> scene = sceneHeld(m_context);
    ViewportWidget& viewport = *m_window.viewport();
    if (!scene || !viewport.uploadDone()) {
        return;
    }
    const size_t items = viewport.scene().items.size();
    for (auto& [held, count] : m_items) {
        if (held.owner_before(scene) || scene.owner_before(held)) {
            continue;
        }
        if (count != items && m_context.viewportReadTimes().kept) {
            fault(str::format("back from the keeper with {} draw items, {} at its first upload", items, count));
        }
        count = items;
        return;
    }
    m_items.emplace_back(scene, items);
}

bool KeptAudit::frontIs(const AssetRef& ref)
{
    const std::optional<AssetRef> held = m_context.mapRef() ? m_context.mapRef() : m_context.modelRef();
    if (!held || !(*held == ref)) {
        fault(str::format("{} expected in front, {} held", ref.name, held ? held->name : std::string("nothing")));
        return false;
    }
    return true;
}

void KeptAudit::expectKept(const AssetRef& ref, bool kept, const char* what)
{
    if (!frontIs(ref)) {
        return;
    }
    if (m_context.viewportReadTimes().kept != kept) {
        fault(str::format("{} came back {} {}", ref.name, kept ? "read again" : "kept", what));
    }
}

std::optional<Vec3> KeptAudit::drawnPosition(u32 id) const
{
    const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
    if (!scene) {
        return std::nullopt;
    }
    for (const render::MapModel& model : scene->objects.models) {
        for (size_t i = 0; i < model.instances.size(); ++i) {
            if (model.instances[i].entityId == id) {
                const glm::vec4& place = model.transforms[i][3];
                return Vec3{place.x, place.y, place.z};
            }
        }
    }
    return std::nullopt;
}

u32 KeptAudit::plainEntity() const
{
    const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
    if (!scene) {
        return 0;
    }
    for (const render::MapModel& model : scene->objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            const map::Entity* entity = m_context.mapEntityById(instance.entityId);
            if (instance.family == map::EntityFamily::Object && !instance.editorHelper && entity != nullptr &&
                entity->hasTransform && m_context.mapReferencesTo(instance.entityId).empty()) {
                return instance.entityId;
            }
        }
    }
    return 0;
}

std::optional<AssetRef> KeptAudit::textureIn(const std::string& pack, const std::string& chunk) const
{
    const project::Catalog& catalog = *m_context.catalog();
    for (const project::AssetEntry* entry : catalog.byKind(AssetKind::Texture)) {
        if ((!chunk.empty() && entry->chunk != chunk) || m_context.editKey(entry->file) != pack) {
            continue;
        }
        const AssetRef ref = catalog.refOf(*entry);
        if (lab::readGameTexture(m_context.project()->gameRoot, pack, ref.chunk)) {
            return ref;
        }
    }
    return std::nullopt;
}

void KeptAudit::replacePicture(const AssetRef& texture)
{
    const std::string pack = m_context.editKey(texture.file);
    Result<lab::TexturePicture> picture = lab::readGameTexture(m_context.project()->gameRoot, pack, texture.chunk);
    if (!picture) {
        fault("the picture of " + texture.name + " does not read: " + picture.error().message);
        return;
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(texture.chunk);
    request.picture = std::make_shared<const lab::TexturePicture>(std::move(*picture));
    m_edited.insert(pack);
    m_context.applyEdit(texture.file, std::move(request));
}

void KeptAudit::discardOwnEdits()
{
    for (const std::string& file : std::exchange(m_edited, {})) {
        if (m_context.edits().find(file)) {
            m_context.discardEdits(file);
        }
    }
}

void KeptAudit::planFresh(const std::string& kase, const AssetRef& ref, const AssetRef& other)
{
    add(kase, [this, other]() { click(other); });
    add(kase, [this, ref]() {
        m_context.keptScenes().drop(ref.toString());
        click(ref);
    });
}

void KeptAudit::planWalk(const std::string& kase)
{
    for (const Document& document : m_documents) {
        add(kase, [this, ref = document.ref]() { click(ref); });
    }
}

void KeptAudit::planModels()
{
    const std::string kase = "a model made way for a model";
    const AssetRef first = m_documents[m_models[0]].ref;
    const AssetRef second = m_documents[m_models[1]].ref;
    add(kase, [this, first]() { click(first); });
    add(kase, [this, second]() {
        m_context.keptScenes().drop(second.toString()); // read, so that it is a model that was read
        click(second);
    });
    add(kase, [this, first]() { click(first); });
    add(kase, [this, first]() { expectKept(first, true, "after a model that was read"); });
}

void KeptAudit::planUndo()
{
    const std::string kase = "an undo and a redo behind the tab of the map";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this]() { moveAside(); });
    add(kase, [this, other]() { click(other); });
    add(kase, [this]() { m_window.m_undo->trigger(); });
    add(kase, [this, map, other]() {
        expectKept(map, false, "after an undo of its file");
        const std::optional<Vec3> drawn = drawnPosition(m_entity);
        if (!drawn || !samePosition(*drawn, m_stood)) {
            fault(str::format("after the undo entity {} drawn at {}, it stood at {}", m_entity,
                              drawn ? positionText(*drawn) : std::string("no place"), positionText(m_stood)));
        }
        click(other);
    });
    add(kase, [this]() { m_window.m_redo->trigger(); });
    add(kase, [this, map]() {
        expectKept(map, false, "after a redo of its file");
        const Vec3 moved{m_stood.x + kShift, m_stood.y, m_stood.z};
        const std::optional<Vec3> drawn = drawnPosition(m_entity);
        if (!drawn || !samePosition(*drawn, moved)) {
            fault(str::format("after the redo entity {} drawn at {}, moved to {}", m_entity,
                              drawn ? positionText(*drawn) : std::string("no place"), positionText(moved)));
        }
        discardOwnEdits();
    });
}

void KeptAudit::moveAside()
{
    m_entity = plainEntity();
    const map::Entity* entity = m_context.mapEntityById(m_entity);
    if (entity == nullptr) {
        fault("no entity of the map stands alone");
        return;
    }
    m_stood = entity->position;
    const render::EntityMove move{m_entity, glm::vec3(m_stood.x, m_stood.y, m_stood.z),
                                  glm::vec3(m_stood.x + kShift, m_stood.y, m_stood.z)};
    m_edited.insert(m_context.editKey(m_context.mapRef()->file));
    m_context.moveMapEntities(std::span<const render::EntityMove>(&move, 1));
}

void KeptAudit::expectStood(const AssetRef& map, const char* what)
{
    if (!frontIs(map)) {
        return;
    }
    const std::optional<Vec3> drawn = drawnPosition(m_entity);
    if (!drawn || !samePosition(*drawn, m_stood)) {
        fault(str::format("entity {} drawn at {}, {} at {}", m_entity,
                          drawn ? positionText(*drawn) : std::string("no place"), what, positionText(m_stood)));
    }
}

void KeptAudit::planDiscard()
{
    const std::string kase = "a discard in front and another tab in the same event";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this]() { moveAside(); });
    add(kase, [this, map, other]() {
        m_context.discardEdits(m_context.editKey(map.file));
        click(other);
    });
    add(kase, [this, map]() { click(map); });
    add(kase, [this, map]() { expectStood(map, "the file as installed has it"); });
}

void KeptAudit::planMapRead()
{
    const std::string kase = "a discard in front and another map read in its place";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this]() { moveAside(); });
    add(kase, [this, map, other]() {
        m_context.discardEdits(m_context.editKey(map.file));
        // read: the map in front stays there until the other one lands
        m_context.keptScenes().drop(other.toString());
        click(other);
    });
    add(kase, [this, map]() { click(map); });
    add(kase, [this, map]() { expectStood(map, "the file as installed has it"); });
}

void KeptAudit::clickOnPictures(const AssetRef& other, bool later)
{
    m_pack = m_context.editKey(m_texture->file);
    auto* once = new QObject(this);
    connect(&m_context, &AppContext::picturesChanged, once, [this, once, other, later](const QString& file) {
        if (file.toStdString() != m_pack) {
            return;
        }
        once->deleteLater();
        if (later) {
            QTimer::singleShot(0, this, [this, other]() { click(other); });
        } else {
            click(other); // in the event the new pictures arrive in
        }
    });
    replacePicture(*m_texture);
}

void KeptAudit::planMapPictures(bool later)
{
    const std::string kase = later ? "a picture of a pack the map in front drew, another tab in the event after"
                                   : "a picture of a pack the map in front drew, another tab in the same event";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this, other, later]() {
        const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
        m_texture.reset();
        for (const render::MapModel& model : scene ? scene->objects.models : std::vector<render::MapModel>{}) {
            for (const render::MapModelPart& part : model.parts) {
                if (!m_texture && part.diffuse && !part.textureChunk.empty()) {
                    m_texture = textureIn(m_context.editKey(model.pack), part.textureChunk);
                }
            }
        }
        if (!m_texture) {
            skip("no picture of the map found in the pack of its model");
            return;
        }
        clickOnPictures(other, later);
    });
    add(kase, [this, map]() { click(map); });
    add(kase, [this, map]() {
        expectKept(map, false, "after a picture it drew was replaced");
        discardOwnEdits();
    });
}

void KeptAudit::planModelPictures(bool later)
{
    const std::string kase = later ? "a picture of a pack the model in front drew, another tab in the event after"
                                   : "a picture of a pack the model in front drew, another tab in the same event";
    const AssetRef model = m_documents[m_models[0]].ref;
    const AssetRef other = m_documents[m_models[1]].ref;
    add(kase, [this, model]() { click(model); });
    add(kase, [this, other, later]() {
        const std::shared_ptr<render::ModelScene>& scene = m_context.modelScene();
        m_texture.reset();
        for (const render::ModelPart& part : scene ? scene->parts : std::vector<render::ModelPart>{}) {
            if (m_texture || !part.diffuse || part.textureChunk.empty()) {
                continue;
            }
            for (const project::AssetEntry* entry : m_context.catalog()->byKind(AssetKind::Texture)) {
                if (entry->chunk == part.textureChunk &&
                    m_context.viewportDrewPicturesOf(m_context.editKey(entry->file))) {
                    m_texture = m_context.catalog()->refOf(*entry);
                    break;
                }
            }
        }
        if (!m_texture) {
            skip("no picture of the model found in a pack it drew");
            return;
        }
        clickOnPictures(other, later);
    });
    add(kase, [this, model]() { click(model); });
    add(kase, [this, model]() {
        expectKept(model, false, "after a picture it drew was replaced");
        discardOwnEdits();
    });
}

void KeptAudit::planPreview()
{
    const std::string kase = "a preview taken over while its scene is kept";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef model = m_documents[m_models[0]].ref;
    add(kase, [this, map, model]() {
        // two more models of the pack of the first one, which no tab shows
        std::vector<AssetRef> free;
        for (const project::AssetEntry* entry : m_context.catalog()->byKind(AssetKind::Model)) {
            const AssetRef ref = m_context.catalog()->refOf(*entry);
            if (ref.file == model.file && m_window.m_tabs.find(TabKind::Asset, ref.toString()) == nullptr) {
                free.push_back(ref);
            }
            if (free.size() == 2) {
                break;
            }
        }
        if (free.size() < 2) {
            skip("no two models of " + model.file.generic_string() + " outside the strip");
            return;
        }
        m_firstPreview = free[0];
        m_preview = free[1];
        m_context.openAssetAs(free[0], TabUse::Preview);
    });
    add(kase, [this, map]() { click(map); });
    add(kase, [this]() {
        // the take-over has a scene to drop only when the first preview was kept
        if (m_firstPreview && !m_context.keptScenes().holds(m_firstPreview->toString())) {
            fault("the scene of the first preview was not kept: its take-over drops nothing");
        }
        if (m_preview) {
            m_context.openAssetAs(*m_preview, TabUse::Preview); // the preview taken over by browsing
        }
    });
    add(kase, [this, map]() {
        if (m_firstPreview && m_context.keptScenes().holds(m_firstPreview->toString())) {
            fault("the scene of the preview taken over is still kept");
        }
        click(map);
    });
}

void KeptAudit::planKeysWhileRead()
{
    const std::string kase = "the keys and the wheel while a tab is read";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this]() {
        m_entity = plainEntity();
        m_context.selectMapEntityById(m_entity);
    });
    add(kase, [this, map, other]() {
        m_context.keptScenes().drop(other.toString()); // read, so that a line stands over the map
        click(other);
        ViewportWidget* viewport = m_window.viewport();
        m_eye = viewport->camera().position();
        const QPointF centre(viewport->width() / 2.0, viewport->height() / 2.0);
        QWheelEvent wheel(centre, viewport->mapToGlobal(centre), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(viewport, &wheel);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Right, Qt::NoModifier);
        QCoreApplication::sendEvent(viewport, &press);
        QCoreApplication::sendEvent(viewport, &release);
        m_window.m_copyEntity->trigger();
        if (viewport->camera().position() != m_eye) {
            fault("the wheel moved the camera of the viewport behind the line of a read");
        }
        if (!m_context.viewportReading()) {
            fault("the tab of " + std::string(m_window.m_tabs.title(*m_window.m_tabs.front())) + " was not read");
        }
        const std::string file = m_context.editKey(map.file);
        if (m_context.edits().find(file)) {
            m_edited.insert(file);
            fault("an edit reached " + map.name + ", which a tab being read stood over");
        }
    });
    add(kase, [this, map]() {
        const std::string file = m_context.editKey(map.file);
        if (m_context.edits().find(file)) {
            m_edited.insert(file);
            fault("an edit reached " + map.name + " after the read, a key pressed while it was behind the line");
        }
        discardOwnEdits();
    });
}

void KeptAudit::planClock()
{
    const std::string kase = "a model playing behind a picture";
    const AssetRef model = m_documents[m_models[0]].ref;
    add(kase, [this, model]() { click(model); });
    add(kase, [this]() {
        if (m_context.player().clipCount() == 0) {
            skip("the model has no clip to play");
            return;
        }
        m_context.selectAnimation(0);
        m_context.setLooping(true);
        m_context.setPlaying(true);
    });
    add(kase, [this]() { openModelPicture(); });
    add(kase, [this]() {
        // the picture is read by a job: the clock is read once it is in front
        if (m_window.m_centre->currentWidget() == m_window.viewport() || m_window.viewport()->isVisible()) {
            fault("the picture is not in front of the viewport");
        }
        if (m_rate != 0.0) {
            fault(str::format("the frame rate of a clock that stands stays at {} fps", static_cast<int>(m_rate)));
        }
        m_clock = m_context.player().timeUs();
    });
    add(kase, [this]() {
        if (m_context.player().timeUs() != m_clock) {
            fault(str::format("the clock went from {} to {} us behind the picture", m_clock,
                              m_context.player().timeUs()));
        }
    });
    add(kase, [this, model]() {
        click(model);
        const u64 back = m_context.player().timeUs();
        if (back != m_clock) {
            fault(str::format("back at {} us, it stood at {} us", back, m_clock));
        }
    });
    add(kase, [this]() {
        if (!m_context.player().playing() || m_context.player().timeUs() == m_clock) {
            fault("the clip does not play on after its tab came back");
        }
        m_context.setPlaying(false);
        if (m_texture) {
            if (const DocumentTab* tab = m_window.m_tabs.find(TabKind::Asset, m_texture->toString())) {
                m_window.closeTab(tab->id);
            }
        }
    });
}

void KeptAudit::openModelPicture()
{
    const std::shared_ptr<render::ModelScene>& scene = m_context.modelScene();
    m_texture.reset();
    for (const render::ModelPart& part : scene ? scene->parts : std::vector<render::ModelPart>{}) {
        for (const project::AssetEntry* entry : m_context.catalog()->byKind(AssetKind::Texture)) {
            if (!m_texture && !part.textureChunk.empty() && entry->chunk == part.textureChunk) {
                m_texture = m_context.catalog()->refOf(*entry);
            }
        }
    }
    if (!m_texture) {
        skip("no picture of the model in the catalog");
        return;
    }
    m_context.openAssetAs(*m_texture, TabUse::Kept);
}

void KeptAudit::planStepInPack()
{
    const std::string kase = "a step in a pack every kept map drew";
    const AssetRef model = m_documents[m_models[0]].ref;
    add(kase, [this, model]() { click(model); });
    add(kase, [this]() {
        std::optional<std::set<std::string>> every;
        for (const size_t index : m_maps) {
            const std::set<std::string>& drawn = m_documents[index].drawn;
            if (!every) {
                every = drawn;
                continue;
            }
            std::set<std::string> both;
            std::set_intersection(every->begin(), every->end(), drawn.begin(), drawn.end(),
                                  std::inserter(both, both.begin()));
            every = std::move(both);
        }
        m_texture.reset();
        for (const std::string& pack : every ? *every : std::set<std::string>{}) {
            if (!m_texture && !m_context.viewportDrewPicturesOf(pack)) {
                m_texture = textureIn(pack);
            }
        }
        if (!m_texture) {
            skip("no pack every map drew holds a texture the model in front did not draw");
            return;
        }
        log::info(kLog, "{} kept scenes, a step in {}", m_context.keptScenes().count(),
                  m_context.editKey(m_texture->file));
        m_app.resetStalls();
        replacePicture(*m_texture);
    });
    add(kase, [this]() {
        if (m_app.stallCount() > 0) {
            fault(str::format("{} events over {} ms, the longest {} ms", m_app.stallCount(),
                              PerfAudit::kStallThresholdMs, static_cast<int>(m_app.longestStallMs())));
        }
        discardOwnEdits();
    });
}

void KeptAudit::planUndrawnPack()
{
    const std::string kase = "a step in a pack the map in front holds in its record and drew no picture of";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this, map]() {
        m_texture.reset();
        size_t undrawn = 0;
        for (const std::string& pack : m_context.viewportSources().packFiles) {
            if (m_context.viewportDrewPicturesOf(pack)) {
                continue;
            }
            ++undrawn;
            m_texture = m_texture ? m_texture : textureIn(pack);
        }
        log::info(kLog, "{}: {} packs of its record it drew no picture of", map.name, undrawn);
        if (!m_texture) {
            skip("no pack of the record of " + map.name + " it drew no picture of holds a texture");
            return;
        }
        replacePicture(*m_texture); // the record of the map in front is checked after the step
    });
    add(kase, [this]() { discardOwnEdits(); });
}

void KeptAudit::planBudget()
{
    const std::string kase = "the budget set to 0";
    const AssetRef model = m_documents[m_models[0]].ref;
    add(kase, [this, model]() { click(model); });
    add(kase, [this]() {
        project::ProjectFile project = *m_context.project();
        m_budgetVideoMb = project.settings.keptScenesVideoMb;
        m_budgetPrivateMb = project.settings.keptScenesPrivateMb;
        log::info(kLog, "{} kept scenes, the budget set to 0", m_context.keptScenes().count());
        project.settings.keptScenesVideoMb = 0;
        project.settings.keptScenesPrivateMb = 0;
        m_app.resetStalls();
        m_context.applyProjectSettings(project);
    });
    add(kase, [this]() {
        if (m_app.stallCount() > 0) {
            fault(str::format("{} events over {} ms, the longest {} ms", m_app.stallCount(),
                              PerfAudit::kStallThresholdMs, static_cast<int>(m_app.longestStallMs())));
        }
        if (m_context.keptScenes().count() != 0) {
            fault(str::format("{} scenes kept under a budget of 0", m_context.keptScenes().count()));
        }
        project::ProjectFile project = *m_context.project();
        project.settings.keptScenesVideoMb = static_cast<u32>(m_budgetVideoMb);
        project.settings.keptScenesPrivateMb = static_cast<u32>(m_budgetPrivateMb);
        m_context.applyProjectSettings(project);
    });
}

void KeptAudit::planHelperBoxes()
{
    const std::string kase = "the helper boxes switched with scenes kept";
    add(kase, [this]() {
        log::info(kLog, "{} kept scenes, the helper boxes switched", m_context.keptScenes().count());
        m_keptAtSwitch.clear();
        for (const KeptSummary& kept : m_context.keptScenes().summary()) {
            m_keptAtSwitch.insert(kept.key);
        }
        m_app.resetStalls();
        m_window.m_helperBoxes->trigger();
    });
    add(kase, [this]() {
        if (m_app.stallCount() > 0) {
            fault(str::format("{} events over {} ms, the longest {} ms", m_app.stallCount(),
                              PerfAudit::kStallThresholdMs, static_cast<int>(m_app.longestStallMs())));
        }
    });
    for (const Document& document : m_documents) {
        add(kase, [this, ref = document.ref]() { click(ref); });
        add(kase, [this, ref = document.ref]() {
            if (!m_keptAtSwitch.contains(ref.toString()) || !frontIs(ref)) {
                return; // not kept when the switch came: read with the helper boxes since
            }
            if (m_context.viewportReadTimes().kept) {
                fault(ref.name + " came back kept, built without the helper boxes");
            }
        });
    }
    add(kase, [this]() { m_window.m_helperBoxes->trigger(); });
}

void KeptAudit::planBoxesWhileRead(bool map)
{
    const std::string kase =
        map ? "the helper boxes switched while a map is read" : "the helper boxes switched while a model is read";
    const AssetRef ref = m_documents[map ? m_maps[0] : m_models[0]].ref;
    const AssetRef other = m_documents[map ? m_maps[1] : m_models[1]].ref;
    add(kase, [this, other]() { click(other); });
    add(kase, [this, ref]() {
        m_context.keptScenes().drop(ref.toString());
        click(ref);
        m_window.m_helperBoxes->trigger(); // in the event its read begins
    });
    add(kase, [this, ref]() {
        if (frontIs(ref) && !m_context.viewportSourcesStand()) {
            fault(ref.name + str::format(" landed built with the helper boxes {} under the switch {}",
                                         m_window.m_helperBoxes->isChecked() ? "hidden" : "shown",
                                         m_window.m_helperBoxes->isChecked() ? "on" : "off"));
        }
        m_window.m_helperBoxes->trigger(); // back: the document in front is read again
    });
}

void KeptAudit::planStepWhileRead()
{
    const std::string kase = "a step of a map undone while its tab is read";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    planFresh(kase, map, other);
    add(kase, [this]() { moveAside(); });
    add(kase, [this, other]() { click(other); });
    add(kase, [this, map]() {
        m_context.keptScenes().drop(map.toString());
        click(map);                 // read from the bytes of its session
        m_window.m_history->undo(); // the step goes in the event the read begins
    });
    add(kase, [this, map]() {
        expectStood(map, "the undo put it back");
        discardOwnEdits();
    });
}

void KeptAudit::planAbsentPack()
{
    const std::string kase = "a pack absent when the scene was built and absent now";
    const AssetRef map = m_documents[m_maps[0]].ref;
    add(kase, [this, map]() { click(map); });
    add(kase, [this, map]() {
        if (!frontIs(map)) {
            return;
        }
        // no map or model of the installation asks for a pack that is not
        // there: the record of the map in view takes the stamp the pack cache
        // takes of one, as a build that asked for it would
        const std::filesystem::path absent = std::filesystem::temp_directory_path() / "th_kept_audit_absent.prp";
        std::error_code ec;
        std::filesystem::remove(absent, ec);
        project::SourceStamps stamps;
        if (m_context.packs().open(absent, &stamps)) {
            fault("a pack opened where no file is");
            return;
        }
        KeptSources record = m_context.viewportSources();
        for (project::SourceStamp& stamp : stamps.take()) {
            record.packs.push_back(std::move(stamp));
        }
        if (!m_context.viewportRecordStands(record)) {
            fault("a record that holds a pack absent then and absent now does not stand: such a scene is never kept");
        }
    });
}

void KeptAudit::planCancelledRead()
{
    const std::string kase = "a read cancelled";
    const AssetRef map = m_documents[m_maps[0]].ref;
    const AssetRef other = m_documents[m_maps[1]].ref;
    add(kase, [this, other]() { click(other); });
    add(kase, [this, map]() {
        m_context.keptScenes().drop(map.toString());
        click(map);
        // as the button of the Jobs panel cancels it
        for (const JobInfo& job : m_context.jobRegistry().snapshot()) {
            if (!job.done() && job.title == "Opening " + map.name) {
                m_context.cancelJob(job.id);
            }
        }
    });
    add(kase, [this, map]() {
        if (m_window.viewport()->readingShown()) {
            fault("a reading line stands over the viewport after the read was cancelled");
        }
        if (m_window.m_tabs.find(TabKind::Asset, map.toString()) != nullptr) {
            fault("the tab of the read cancelled stays, its document nowhere");
        }
        const std::optional<std::uint64_t> front = m_window.m_tabs.front();
        const auto record = front ? m_window.m_tabRecords.find(*front) : m_window.m_tabRecords.end();
        if (record == m_window.m_tabRecords.end() || !m_window.holdsDocument(record->second)) {
            fault("the tab in front after the cancel shows no document of its own");
        }
        m_context.openAssetAs(map, TabUse::Kept); // its tab back for the cases after
    });
}

void KeptAudit::expectNothingInspected(const char* what)
{
    if (!m_window.m_tabs.tabs().empty()) {
        fault(str::format("{}: {} tabs left", what, m_window.m_tabs.tabs().size()));
    }
    const QString title = m_window.m_inspector->title();
    if (title != QStringLiteral("Nothing selected")) {
        fault(str::format("{}: the Inspector names {}", what, title.toStdString()));
    }
}

void KeptAudit::planNoTabLeft()
{
    const std::string kase = "no tab left, the Inspector names nothing";
    const AssetRef map = m_documents[m_maps[0]].ref;
    add(kase, [this]() {
        discardOwnEdits(); // no question about unsaved edits
        m_window.closeTabsBut(std::nullopt);
    });
    add(kase, [this, map]() {
        expectNothingInspected("every tab closed");
        // picked in the Assets list, then opened alone and its read cancelled
        // as the button of the Jobs panel cancels it
        m_context.select(m_context.catalog()->find(map));
        m_context.keptScenes().drop(map.toString());
        m_context.openAssetAs(map, TabUse::Kept);
        for (const JobInfo& job : m_context.jobRegistry().snapshot()) {
            if (!job.done() && job.title == "Opening " + map.name) {
                m_context.cancelJob(job.id);
            }
        }
    });
    add(kase, [this]() { expectNothingInspected("the read of the only tab cancelled"); });
    // the tabs back for the walk and the close after
    for (const Document& document : m_documents) {
        add(kase, [this, ref = document.ref]() { m_context.openAssetAs(ref, TabUse::Kept); });
    }
}

void KeptAudit::planClipPacks()
{
    const std::string kase = "the packs of the shared clips in the record of a model";
    const AssetRef model = m_documents[m_models[0]].ref;
    const AssetRef other = m_documents[m_models[1]].ref;
    planFresh(kase, model, other); // read: its shared clips matched by a job of their own
    add(kase, []() {});            // the matching of the clips lands
    add(kase, [this, model]() {
        if (frontIs(model)) {
            checkClipPacks(model);
        }
    });
}

void KeptAudit::checkClipPacks(const AssetRef& model)
{
    // the pack each shared clip was read from, by the index the match read it
    // through (a chunk is one clip there); one the build of the model opened
    // anyway proves nothing of the record
    const std::shared_ptr<const project::AnimationIndex> index = m_context.animationIndexHeld();
    if (!index) {
        skip("the clips of the installation are not indexed");
        return;
    }
    std::unordered_map<std::string, u32> fileOf;
    for (const project::AnimationSignature& clip : index->clips()) {
        fileOf.emplace(clip.chunk, clip.file);
    }
    const std::vector<std::shared_ptr<const geometry::Animation>>& clips = m_context.modelScene()->animations;
    const std::vector<float>& shares = m_context.animationMatches();
    const std::vector<std::string> built = m_context.viewportBuiltPackFiles();
    const std::vector<std::string> recorded = m_context.viewportSources().packFiles;
    const auto holds = [](const std::vector<std::string>& packs, const std::string& pack) {
        return std::find(packs.begin(), packs.end(), pack) != packs.end();
    };
    size_t shared = 0;
    size_t outside = 0;
    for (size_t i = 0; i < clips.size() && i < shares.size(); ++i) {
        const auto found = shares[i] < 0.0f ? fileOf.end() : fileOf.find(clips[i]->chunk);
        shared += shares[i] < 0.0f ? 0 : 1;
        const std::string pack = found != fileOf.end() ? m_context.editKey(index->files()[found->second]) : "";
        if (pack.empty() || holds(built, pack)) {
            continue;
        }
        ++outside;
        if (!holds(recorded, pack)) {
            fault("the pack " + pack + " of the shared clip " + clips[i]->name +
                  ", which the build did not open, is not in the record of " + model.name);
            return;
        }
    }
    if (outside == 0) {
        skip(shared == 0 ? "no shared clip matched to " + model.name
                         : "every shared clip of " + model.name + " lies in a pack its build opened");
        return;
    }
    log::info(kLog, "{}: {} shared clips, {} of them from packs its build did not open, in its record", model.name,
              shared, outside);
}
} // namespace th::app
