#pragma once

#include <QApplication>
#include <QElapsedTimer>
#include <QObject>

#include <cstddef>
#include <vector>

class QTimer;

namespace th::app {

class AppContext;
class MainWindow;

/// The application object with a clock around every event it delivers. With
/// a threshold set, an event whose handler held the UI thread longer than the
/// threshold is logged with the receiver and the event type: that is where
/// the interface froze. Off (the default) it is QApplication and nothing else.
class TimedApplication : public QApplication
{
public:
    using QApplication::QApplication;

    bool notify(QObject* receiver, QEvent* event) override;

    /// Events of the UI thread that take at least this long are logged; zero
    /// switches the clock off.
    void setStallThresholdMs(int ms) { m_thresholdMs = ms; }

    /// Stalls seen so far at the top of the event nesting: events delivered
    /// from inside another handler are logged but not counted twice.
    [[nodiscard]] size_t stallCount() const { return m_stallCount; }
    [[nodiscard]] double longestStallMs() const { return m_longestStallMs; }
    /// Counts the stalls from naught again.
    void resetStalls()
    {
        m_stallCount = 0;
        m_longestStallMs = 0.0;
    }

private:
    int m_thresholdMs = 0;
    int m_depth = 0;
    size_t m_stallCount = 0;
    double m_longestStallMs = 0.0;
};

/// `--audit perf`: times the run from the start of the process to the catalog,
/// to the open map and to its first frame, logs the stalls of the UI thread
/// over 100 ms, the peak memory of the process at the end, and quits once the
/// scene has settled, so a script can run the application over several maps
/// and read the numbers out of the log.
class PerfAudit : public QObject
{
    Q_OBJECT
public:
    /// Stalls of this length and longer are logged and counted.
    static constexpr int kStallThresholdMs = 100;
    /// Quiet time after the last milestone before the audit ends: late work
    /// (thumbnails, inspector rows) still has to show up as a stall.
    static constexpr int kSettleMs = 3000;
    /// The audit ends with a failure line if nothing arrives by then.
    static constexpr int kDeadlineMs = 300000;

    /// `sinceStart` was started at the top of main(). `expectsMap` says a map
    /// is going to open (--open names one), so the audit waits for its frame.
    PerfAudit(TimedApplication& app, AppContext& context, const QElapsedTimer& sinceStart, bool expectsMap);

    /// Called once the main window exists; the first frame of a map is read
    /// off its viewport.
    void attach(MainWindow& window);

private:
    void milestone(const char* what);
    void settleThen(const char* reason);
    void finish(const char* reason);

    TimedApplication& m_app;
    AppContext& m_context;
    const QElapsedTimer& m_sinceStart;
    bool m_expectsMap;
    bool m_awaitingFrame = false;
    bool m_finished = false;
};

/// `--audit tabs`: once the documents of the --open switches have drawn and
/// the run has settled, brings every tab of the strip to the front once in
/// its order (the parked ones are read then), then kRounds rounds of the same
/// walk, each switch timed by the window from the click to the whole frame and
/// logged there; the memory of the process is logged after the opens, after
/// the first walk and at the end, and the run quits. The strip is expected to
/// hold the maps and models of the --open switches alone.
class TabsAudit : public QObject
{
    Q_OBJECT
public:
    static constexpr int kRounds = 10;
    /// Quiet time after the last whole frame before the next click: the jobs a
    /// document starts after it lands (the shared clips of a model) end first.
    static constexpr int kQuietMs = 1500;

    TabsAudit(TimedApplication& app, AppContext& context, MainWindow& window);

private:
    void next();
    /// The private bytes and the dedicated video memory Windows counts for
    /// the process, the bytes the scenes hold on the card by what was
    /// allocated for them, and the scene of the viewport by both counts.
    void memoryLine(const char* when);
    /// The same in an event of its own, the clock of the stalls off for it;
    /// the walk goes on after it.
    void logMemory(const char* when);

    TimedApplication& m_app;
    AppContext& m_context;
    MainWindow& m_window;
    QTimer* m_quiet = nullptr;
    /// The places of the strip still to be clicked, and the ones after which
    /// the memory is logged.
    std::vector<size_t> m_clicks;
    size_t m_firstWalk = 0;
    size_t m_done = 0;
    bool m_started = false;
};

} // namespace th::app
