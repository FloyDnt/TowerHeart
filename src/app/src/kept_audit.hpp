#pragma once

#include <th/core/asset.hpp>
#include <th/core/types.hpp>

#include <QObject>
#include <glm/vec3.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class QTimer;

namespace th::app {

class AppContext;
class MainWindow;
class TimedApplication;

/// `--audit kept`: plays the cases that end or keep a scene through the
/// handlers the mouse and the keys call, on the maps and the models of the
/// --open switches (two of each at least), one step an event once the run is
/// quiet. It logs one line a case, `kept: <case>: ok` or `kept: <case>: FAULT
/// <what was seen>` or `kept: <case>: skipped: <why>` where the documents given
/// cannot play it, and quits with 0 when no case failed, 1 otherwise. After
/// every step it looks for a kept scene whose key is no tab of the strip and,
/// for a scene back from the keeper, compares the count of its draw items with
/// the count of its first upload. It stands in for the input the rules of the
/// tool keep off the owner's desktop.
class KeptAudit : public QObject
{
    Q_OBJECT
public:
    /// Quiet time after the last whole frame or job before the next step.
    static constexpr int kQuietMs = 1200;
    /// How long a step may wait for the run to be quiet before the audit gives up.
    static constexpr int kDeadlineMs = 600000;

    KeptAudit(TimedApplication& app, AppContext& context, MainWindow& window);

private:
    struct Step
    {
        std::string kase;
        std::function<void()> act;
    };
    /// One map or model of the strip and what the audit learnt of it.
    struct Document
    {
        AssetRef ref;
        bool map = false;
        /// The edit keys of the packs it drew pictures of, once it was in front.
        std::set<std::string> drawn;
    };

    void next();
    void start();
    /// The steps of each case, in order.
    void planModels();
    void planUndo();
    void planDiscard();
    void planMapRead();
    /// Moves an object of the map in front standing alone by kShift along x
    /// (m_entity, where it stood in m_stood).
    void moveAside();
    /// The map in front draws m_entity where it stood.
    void expectStood(const AssetRef& map, const char* what);
    /// `later`: the other tab is brought in the event after the one the new
    /// pictures arrive in, before the read again lands.
    void planMapPictures(bool later);
    void planModelPictures(bool later);
    /// Clicks `other` when the pictures of the pack of m_texture arrive, in
    /// that event or the one after it.
    void clickOnPictures(const AssetRef& other, bool later);
    void planPreview();
    void planStepInPack();
    /// A step in a pack of the record of the map in front that it drew no
    /// picture of (the pack of a model whose pictures lie elsewhere).
    void planUndrawnPack();
    void planBudget();
    void planHelperBoxes();
    /// The helper boxes switched in the event the read of a map (`map`) or of a
    /// model begins.
    void planBoxesWhileRead(bool map);
    void planStepWhileRead();
    void planAbsentPack();
    void planCancelledRead();
    /// Every tab closed, then the read of the only tab cancelled: the
    /// Inspector names nothing either time.
    void planNoTabLeft();
    /// No tab is left and the Inspector names nothing; a fault naming `what`
    /// otherwise.
    void expectNothingInspected(const char* what);
    void planClipPacks();
    void planClock();
    /// Opens a picture of the model in front in a tab of its own (m_texture).
    void openModelPicture();
    void planKeysWhileRead();
    void planWalk(const std::string& kase);
    /// Brings `ref` to the front read afresh: `other` first, then `ref` with
    /// no scene kept for it.
    void planFresh(const std::string& kase, const AssetRef& ref, const AssetRef& other);
    /// Closes the window with the scenes kept, timed.
    void closeWindow();
    void finish();

    void add(const std::string& kase, std::function<void()> act);
    void fault(const std::string& what);
    /// The documents given cannot play the case in hand: its steps left are
    /// passed by, and it is counted apart from the failed ones.
    void skip(const std::string& why);
    /// The shared clips of the model in front: the pack of each one its build
    /// did not open is in its record.
    void checkClipPacks(const AssetRef& model);
    /// Brings the tab of `ref` to the front as a click on it does.
    void click(const AssetRef& ref);
    /// What the audit checks after every step.
    void checkStep();
    void checkKeys();
    void checkItems();
    /// The document held by the viewport came back from the keeper (true), or
    /// was read; a fault when it is not `ref`.
    [[nodiscard]] bool frontIs(const AssetRef& ref);
    void expectKept(const AssetRef& ref, bool kept, const char* what);
    /// The position the scene in view draws entity `id` at; none when it draws none.
    [[nodiscard]] std::optional<Vec3> drawnPosition(u32 id) const;
    /// An object of the map in view standing alone: its id, 0 for none.
    [[nodiscard]] u32 plainEntity() const;
    /// A texture of the catalog stored in `pack` (an edit key), `chunk` when
    /// given; none when there is none.
    [[nodiscard]] std::optional<AssetRef> textureIn(const std::string& pack, const std::string& chunk = {}) const;
    /// Replaces the picture `texture` with itself through the session of its
    /// pack: a step of that session, new pictures for the window.
    void replacePicture(const AssetRef& texture);
    /// Ends every session of an edit the audit made.
    void discardOwnEdits();
    [[nodiscard]] Document* documentOf(const AssetRef& ref);

    TimedApplication& m_app;
    AppContext& m_context;
    MainWindow& m_window;
    QTimer* m_quiet = nullptr;
    std::vector<Step> m_steps;
    size_t m_next = 0;
    bool m_started = false;
    std::string m_case;
    /// The faults of each case, the cases in the order they ran.
    std::vector<std::string> m_cases;
    std::map<std::string, std::vector<std::string>> m_faults;
    /// Why a case was skipped, by the case.
    std::map<std::string, std::string> m_skips;
    std::vector<Document> m_documents;
    std::vector<size_t> m_maps;
    std::vector<size_t> m_models;
    /// The draw items each scene went up with first, by its identity.
    std::vector<std::pair<std::weak_ptr<const void>, size_t>> m_items;
    /// The files the audit edited.
    std::set<std::string> m_edited;
    /// The keys of kept scenes without a tab said already.
    std::set<std::string> m_tabless;
    /// The keys kept when the helper boxes were switched.
    std::set<std::string> m_keptAtSwitch;
    /// Values a case carries from one step to the next.
    u32 m_entity = 0;
    Vec3 m_stood;
    u64 m_clock = 0;
    std::string m_pack;
    std::optional<AssetRef> m_texture;
    std::optional<AssetRef> m_preview;
    std::optional<AssetRef> m_firstPreview;
    /// The frame rate the viewport said last (frameRateChanged).
    double m_rate = 0.0;
    /// The camera of the viewport before an input that must not reach it.
    glm::vec3 m_eye{0.0f};
    u64 m_budgetVideoMb = 0;
    u64 m_budgetPrivateMb = 0;
};

} // namespace th::app
