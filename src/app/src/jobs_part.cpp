#include "jobs_part.hpp"

#include <QMetaObject>

#include <exception>
#include <memory>
#include <utility>

namespace th::app {

JobsPart::JobsPart(QObject* parent) : QObject(parent)
{
    m_registry.setListener([this](JobRegistry::Event event, u64 id) {
        // reported from the worker thread: hop to the UI thread before any
        // panel gets to touch a widget
        QMetaObject::invokeMethod(
            this,
            [this, event, id]() {
                switch (event) {
                case JobRegistry::Event::Started: emit jobStarted(id); break;
                case JobRegistry::Event::Updated: emit jobUpdated(id); break;
                case JobRegistry::Event::Finished: emit jobFinished(id); break;
                }
            },
            Qt::QueuedConnection);
    });
}

u64 JobsPart::runTracked(const QString& title, JobBody body)
{
    auto cancel = std::make_shared<CancelToken>();
    const u64 id = m_registry.add(title.toStdString(), cancel);
    // the token is not handed to submit(): a job dropped before it starts never
    // runs its body, and the registry would keep a row that never ends
    m_jobs.submit([this, id, cancel, body = std::move(body)]() {
        JobState state = JobState::Finished;
        std::string message;
        try {
            const JobProgress progress = [this, id](float fraction, const std::string& text) {
                m_registry.update(id, fraction, text);
            };
            if (Status status = body(progress, *cancel); !status) {
                state = JobState::Failed;
                message = status.error().message;
            }
        } catch (const std::exception& e) {
            state = JobState::Failed;
            message = e.what();
        }
        if (cancel->cancelled() || message == kCancelledMessage) {
            state = JobState::Cancelled;
            message = kCancelledMessage;
        }
        m_registry.finish(id, state, message);
    });
    return id;
}

void JobsPart::cancel(u64 id)
{
    if (id != 0) {
        m_registry.cancel(id);
    }
}

void JobsPart::stopAll()
{
    m_registry.cancelAll();
    m_jobs.waitIdle();
    m_registry.setListener(nullptr);
}

} // namespace th::app
