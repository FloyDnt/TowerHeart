#include "perf_audit.hpp"

#include "app_context.hpp"
#include "main_window.hpp"
#include "viewport_widget.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/core/types.hpp>
#include <th/render/gpu_resources.hpp>

#include <QCoreApplication>
#include <QEvent>
#include <QMetaEnum>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h and pdh.h use the types windows.h declares, so they come second
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#endif

namespace th::app {

namespace {

constexpr const char* kLog = "perf";

std::string eventName(const QEvent* event)
{
    const int type = static_cast<int>(event->type());
    if (const char* key = QMetaEnum::fromType<QEvent::Type>().valueToKey(type)) {
        return key;
    }
    return "event " + std::to_string(type);
}

std::string receiverName(const QObject* receiver)
{
    std::string name = receiver->metaObject()->className();
    const QString object = receiver->objectName();
    if (!object.isEmpty()) {
        name += " \"" + object.toStdString() + "\"";
    }
    return name;
}

/// Working set of the process now and at its highest, in megabytes; zero on
/// a platform without the query.
struct MemoryUse
{
    u64 workingSetMb = 0;
    u64 peakWorkingSetMb = 0;
    u64 privateMb = 0;
};

MemoryUse memoryUse()
{
    MemoryUse use;
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters))) {
        use.workingSetMb = counters.WorkingSetSize >> 20;
        use.peakWorkingSetMb = counters.PeakWorkingSetSize >> 20;
        use.privateMb = counters.PrivateUsage >> 20;
    }
#endif
    return use;
}

/// The dedicated video memory Windows counts for this process (the GPU
/// Process Memory counter, summed over the adapters), in bytes; zero where
/// the counter cannot be read.
u64 dedicatedVideoBytes()
{
    u64 total = 0;
#if defined(_WIN32)
    PDH_HQUERY query = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
        return 0;
    }
    const std::wstring path =
        L"\\GPU Process Memory(pid_" + std::to_wstring(GetCurrentProcessId()) + L"_*)\\Dedicated Usage";
    PDH_HCOUNTER counter = nullptr;
    DWORD size = 0;
    DWORD count = 0;
    if (PdhAddEnglishCounterW(query, path.c_str(), 0, &counter) == ERROR_SUCCESS &&
        PdhCollectQueryData(query) == ERROR_SUCCESS &&
        PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr) ==
            static_cast<PDH_STATUS>(PDH_MORE_DATA)) {
        std::vector<std::byte> buffer(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) == ERROR_SUCCESS) {
            for (DWORD i = 0; i < count; ++i) {
                total += static_cast<u64>(std::max<LONGLONG>(items[i].FmtValue.largeValue, 0));
            }
        }
    }
    PdhCloseQuery(query);
#endif
    return total;
}

/// The kept scenes, the one out of sight longest first, each with what it
/// holds in the process and on the card.
std::string keptText(const SceneKeeper& kept)
{
    std::string text = str::format("kept {} scenes, {} MB in the process, {} MB on the card", kept.count(),
                                   kept.processBytes() >> 20, kept.videoBytes() >> 20);
    for (const KeptSummary& scene : kept.summary()) {
        text += str::format("; {} {} / {} MB", scene.key, scene.processBytes >> 20, scene.videoBytes >> 20);
    }
    return text;
}

} // namespace

bool TimedApplication::notify(QObject* receiver, QEvent* event)
{
    // the threshold the event started under: an audit may switch the clock
    // off inside a handler for the next event
    const int threshold = m_thresholdMs;
    if (threshold <= 0 || QThread::currentThread() != thread()) {
        return QApplication::notify(receiver, event);
    }
    const auto started = std::chrono::steady_clock::now();
    ++m_depth;
    const bool handled = QApplication::notify(receiver, event);
    --m_depth;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (ms >= threshold) {
        if (m_depth == 0) {
            ++m_stallCount;
            m_longestStallMs = std::max(m_longestStallMs, ms);
        }
        log::info(kLog, "stall {} ms in {} ({}), depth {}", static_cast<int>(ms), receiverName(receiver),
                  eventName(event), m_depth + 1);
    }
    return handled;
}

PerfAudit::PerfAudit(TimedApplication& app, AppContext& context, const QElapsedTimer& sinceStart, bool expectsMap)
    : QObject(&app), m_app(app), m_context(context), m_sinceStart(sinceStart), m_expectsMap(expectsMap)
{
    m_app.setStallThresholdMs(kStallThresholdMs);
    connect(&m_context, &AppContext::catalogReady, this, [this]() {
        milestone("catalog ready");
        if (!m_expectsMap) {
            settleThen("catalog settled");
        }
    });
    connect(&m_context, &AppContext::catalogFailed, this, [this](const QString&) { finish("catalog failed"); });
    connect(&m_context, &AppContext::mapOpened, this, [this](const QString&) {
        milestone("map opened");
        m_awaitingFrame = true;
    });
    connect(&m_context, &AppContext::mapFailed, this, [this](const QString&) { finish("map failed"); });
    QTimer::singleShot(kDeadlineMs, this, [this]() { finish("deadline"); });
}

void PerfAudit::attach(MainWindow& window)
{
    connect(window.viewport(), &ViewportWidget::statsChanged, this, [this](unsigned, quint64, unsigned) {
        if (!m_awaitingFrame) {
            return;
        }
        m_awaitingFrame = false;
        milestone("first frame");
        settleThen("map settled");
    });
}

void PerfAudit::milestone(const char* what)
{
    const MemoryUse use = memoryUse();
    log::info(kLog, "{} at {} ms, working set {} MB", what, m_sinceStart.elapsed(), use.workingSetMb);
}

void PerfAudit::settleThen(const char* reason)
{
    QTimer::singleShot(kSettleMs, this, [this, reason]() { finish(reason); });
}

void PerfAudit::finish(const char* reason)
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    const MemoryUse use = memoryUse();
    log::info(kLog, "{}: {} ms, peak working set {} MB, private {} MB, {} stalls over {} ms, longest {} ms", reason,
              m_sinceStart.elapsed(), use.peakWorkingSetMb, use.privateMb, m_app.stallCount(), kStallThresholdMs,
              static_cast<int>(m_app.longestStallMs()));
    log::info(kLog, "{}", keptText(m_context.keptScenes()));
    QCoreApplication::quit();
}

TabsAudit::TabsAudit(TimedApplication& app, AppContext& context, MainWindow& window)
    : QObject(&app), m_app(app), m_context(context), m_window(window), m_quiet(new QTimer(this))
{
    m_app.setStallThresholdMs(PerfAudit::kStallThresholdMs);
    m_quiet->setSingleShot(true);
    m_quiet->setInterval(kQuietMs);
    connect(m_quiet, &QTimer::timeout, this, &TabsAudit::next);
    // a whole frame or a job that ends starts the quiet time over
    connect(window.viewport(), &ViewportWidget::wholeFrameDrawn, m_quiet, qOverload<>(&QTimer::start));
    connect(&m_context, &AppContext::jobFinished, m_quiet, qOverload<>(&QTimer::start));
    m_quiet->start();
}

void TabsAudit::next()
{
    if (m_context.viewportReading() || !m_context.catalog()) {
        m_quiet->start(); // a document or the catalog is still on its way
        return;
    }
    if (!m_started) {
        m_started = true;
        logMemory("after the opens");
        const size_t tabs = m_window.tabCount();
        for (size_t place = 0; place < tabs; ++place) {
            m_clicks.push_back(place);
        }
        m_firstWalk = m_clicks.size();
        for (int round = 0; round < kRounds && tabs > 1; ++round) {
            for (size_t place = 0; place < tabs; ++place) {
                m_clicks.push_back(place);
            }
        }
        return;
    }
    if (m_done == m_firstWalk) {
        m_firstWalk = static_cast<size_t>(-1);
        logMemory("after every tab was read once");
        return;
    }
    if (m_done == m_clicks.size()) {
        log::info(kLog, "tabs audit: {} switches, {} stalls over {} ms, longest {} ms", m_clicks.size(),
                  m_app.stallCount(), PerfAudit::kStallThresholdMs, static_cast<int>(m_app.longestStallMs()));
        // the counter of Windows takes up to 260 ms to read: in an event that
        // starts with the clock off, so that no event the audit times holds
        // it; the close of the window (which quit() asks for) in one of its
        // own, timed
        m_app.setStallThresholdMs(0);
        QTimer::singleShot(0, this, [this]() {
            memoryLine("at the end");
            m_app.setStallThresholdMs(PerfAudit::kStallThresholdMs);
            QTimer::singleShot(0, this, [this]() {
                const size_t kept = m_context.keptScenes().count();
                QElapsedTimer clock;
                clock.start();
                m_window.close();
                log::info(kLog, "the window closed in {} ms with {} scenes kept", clock.elapsed(), kept);
                m_app.setStallThresholdMs(0);
                QCoreApplication::quit();
            });
        });
        return;
    }
    m_window.clickTab(m_clicks[m_done++]);
    m_quiet->start(); // a click on the tab in front draws nothing new
}

void TabsAudit::logMemory(const char* when)
{
    // the counter of Windows takes a few hundred milliseconds to read: in an
    // event of its own with the clock of the stalls off, then the walk goes on
    m_app.setStallThresholdMs(0);
    QTimer::singleShot(0, this, [this, when]() {
        memoryLine(when);
        m_app.setStallThresholdMs(PerfAudit::kStallThresholdMs);
        next();
    });
}

void TabsAudit::memoryLine(const char* when)
{
    const MemoryUse use = memoryUse();
    ViewportWidget& viewport = *m_window.viewport();
    u64 scenePrivate = 0;
    if (const std::shared_ptr<render::MapScene>& map = m_context.mapScene()) {
        scenePrivate = render::privateBytesOf(*map);
    } else if (const std::shared_ptr<render::ModelScene>& model = m_context.modelScene()) {
        scenePrivate = render::privateBytesOf(*model);
    }
    QElapsedTimer counter;
    counter.start();
    const u64 dedicated = dedicatedVideoBytes();
    const qint64 counterMs = counter.elapsed();
    log::info(kLog,
              "memory {}: private {} MB, dedicated video {} MB (Windows); scenes on the card {} MB allocated; the "
              "scene in view {} KB on the card, {} KB in the process; {}; the counter of Windows read in {} ms",
              when, use.privateMb, dedicated >> 20, render::videoBytesAllocated() >> 20,
              render::videoBytesOf(viewport.scene()) >> 10, scenePrivate >> 10, keptText(m_context.keptScenes()),
              counterMs);
}

} // namespace th::app
