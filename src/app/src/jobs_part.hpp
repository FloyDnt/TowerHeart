#pragma once

#include "job_registry.hpp"

#include <th/core/job_system.hpp>
#include <th/core/result.hpp>

#include <QObject>
#include <QString>

#include <functional>
#include <string>

namespace th::app {

/// The work of the application off the UI thread: the worker pool and the
/// registry the Jobs panel lists. A part of AppContext; the other parts run
/// their jobs here and read how each one ended from the registry.
class JobsPart : public QObject
{
    Q_OBJECT
public:
    /// What a job body fails with to end as cancelled, the same way a flagged
    /// token ends it.
    static constexpr const char* kCancelledMessage = "cancelled";

    /// Progress sink handed to a tracked job body: fraction 0..1 and a short
    /// message. Safe to call from the worker thread the body runs on.
    using JobProgress = std::function<void(float fraction, const std::string& message)>;

    /// Body of a tracked job. An error ends the job as failed, except for the
    /// literal "cancelled", which ends it the same way a flagged token does.
    using JobBody = std::function<Status(const JobProgress& progress, const CancelToken& cancel)>;

    explicit JobsPart(QObject* parent = nullptr);

    [[nodiscard]] JobSystem& jobs() { return m_jobs; }
    /// Long running work the user can watch and stop.
    [[nodiscard]] JobRegistry& registry() { return m_registry; }

    /// Runs the body on the worker pool and publishes it in the registry.
    /// Returns the job id; the job signals below carry the same id.
    u64 runTracked(const QString& title, JobBody body);
    /// Stops the job with that id; 0 names none.
    void cancel(u64 id);
    /// Cancels every job, waits for the pool to run dry and stops reporting:
    /// the last thing the context does before its parts go.
    void stopAll();

signals:
    /// Emitted on the UI thread, whichever thread reported the change.
    void jobStarted(quint64 id);
    void jobUpdated(quint64 id);
    void jobFinished(quint64 id);

private:
    JobSystem m_jobs;
    JobRegistry m_registry;
};

} // namespace th::app
