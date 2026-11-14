#include "drop_audit.hpp"

#include "app_context.hpp"
#include "panels/asset_browser.hpp"
#include "template_drag.hpp"
#include "viewport_widget.hpp"

#include <th/core/log.hpp>
#include <th/map/map.hpp>

#include <QCoreApplication>
#include <QDropEvent>
#include <QMimeData>
#include <QTimer>
#include <QWidget>
#include <QWindow>

namespace th::app {

namespace {

/// "ClassName" or "ClassName 'objectName'" of a widget, "none" for null.
std::string widgetName(const QWidget* widget)
{
    if (widget == nullptr) {
        return "none";
    }
    std::string name = widget->metaObject()->className();
    if (!widget->objectName().isEmpty()) {
        name += " '" + widget->objectName().toStdString() + "'";
    }
    return name;
}

/// The widget a drag at `at` of `window` reaches: the deepest child there, or
/// the first of its parents that takes drops, up to the window.
const QWidget* dropTargetAt(const QWidget& window, const QPoint& at)
{
    const QWidget* widget = window.childAt(at);
    if (widget == nullptr) {
        widget = &window;
    }
    while (widget != nullptr && !widget->isWindow() && !widget->acceptDrops()) {
        widget = widget->parentWidget();
    }
    return widget != nullptr && widget->acceptDrops() ? widget : nullptr;
}

} // namespace

DropAudit::DropAudit(AppContext& context, QWidget& window, u32 templateId)
    : QObject(&window), m_context(context), m_window(window), m_templateId(templateId)
{
    connect(&m_context, &AppContext::mapOpened, this, [this]() {
        if (!std::exchange(m_started, true)) {
            QTimer::singleShot(kSettleMs, this, &DropAudit::drag);
        }
    });
    connect(&m_context, &AppContext::mapReloaded, this, &DropAudit::landed);
    connect(&m_context, &AppContext::mapPatched, this, &DropAudit::landed);
    connect(&m_context, &AppContext::editFailed, this, [this](const QString&, const QString& message) {
        if (m_dropped) {
            finish(1, "drop audit: the add was refused: " + message.toStdString());
        }
    });
    QTimer::singleShot(kDeadlineMs, this, [this]() { finish(1, "drop audit: nothing was added in time"); });
    log::info("app", "drop audit: template {} is dropped on the viewport once the map is open", m_templateId);
}

QPoint DropAudit::startPoint() const
{
    // a panel floated out of the window lies in another window
    if (const auto* assets = m_window.findChild<AssetBrowser*>(); assets != nullptr && assets->isVisible()) {
        const QPoint middle = m_window.mapFromGlobal(assets->mapToGlobal(assets->rect().center()));
        if (m_window.rect().contains(middle)) {
            return middle;
        }
    }
    return QPoint(2, 2);
}

void DropAudit::report(const char* step, const QPoint& at, const QDropEvent& event) const
{
    log::info("app", "drop audit: {} at {}, {} of the window over {}, taken by {}: {}, action {}", step, at.x(), at.y(),
              widgetName(m_window.childAt(at)), widgetName(dropTargetAt(m_window, at)),
              event.isAccepted() ? "accepted" : "refused", static_cast<int>(event.dropAction()));
}

void DropAudit::drag()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    auto* viewport = m_window.findChild<ViewportWidget*>();
    QWindow* handle = m_window.windowHandle();
    if (!file || viewport == nullptr || handle == nullptr) {
        finish(1, "drop audit: no map, viewport or window to drop on");
        return;
    }
    for (const map::EntityGroup& group : file->groups) {
        for (const map::Entity& entity : group.entities) {
            m_before.insert(entity.id);
        }
    }
    QMimeData mime;
    mime.setData(QString::fromLatin1(kTemplateMimeType), QByteArray::number(m_templateId));
    const QPoint start = startPoint();
    const QPoint middle = viewport->mapTo(&m_window, viewport->rect().center());
    // the window of the system hands its events to the top level window, which
    // finds the widget under the point the way a drag of the system has it
    QDragEnterEvent enter(QPointF(start), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &enter);
    report("enter", start, enter);
    QDragMoveEvent move(QPointF(middle), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &move);
    report("move", middle, move);
    QDropEvent drop(QPointF(middle), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    m_dropped = true;
    QCoreApplication::sendEvent(handle, &drop);
    report("drop", middle, drop);
    if (!drop.isAccepted()) {
        finish(1, "drop audit: the window did not take the drop");
    }
}

void DropAudit::landed()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!m_dropped || m_finished || !file) {
        return;
    }
    for (const map::EntityGroup& group : file->groups) {
        for (const map::Entity& entity : group.entities) {
            if (!m_before.contains(entity.id)) {
                finish(0, str::format("drop audit: entity {} added from template {} at {}, {}, {} in {}", entity.id,
                                      entity.templateId, entity.position.x, entity.position.y, entity.position.z,
                                      group.name));
                return;
            }
        }
    }
}

void DropAudit::finish(int code, const std::string& line)
{
    if (std::exchange(m_finished, true)) {
        return;
    }
    if (code == 0) {
        log::info("app", "{}", line);
    } else {
        log::error("app", "{}", line);
    }
    QCoreApplication::exit(code);
}

} // namespace th::app
