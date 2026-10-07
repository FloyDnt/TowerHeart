#include "perf_audit.hpp"

#include "app_context.hpp"
#include "main_window.hpp"
#include "viewport_widget.hpp"

#include <th/core/log.hpp>
#include <th/core/types.hpp>

#include <QCoreApplication>
#include <QEvent>
#include <QMetaEnum>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h uses the types windows.h declares, so it has to come second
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

} // namespace

bool TimedApplication::notify(QObject* receiver, QEvent* event)
{
    if (m_thresholdMs <= 0 || QThread::currentThread() != thread()) {
        return QApplication::notify(receiver, event);
    }
    const auto started = std::chrono::steady_clock::now();
    ++m_depth;
    const bool handled = QApplication::notify(receiver, event);
    --m_depth;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (ms >= m_thresholdMs) {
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
    QCoreApplication::quit();
}

} // namespace th::app
