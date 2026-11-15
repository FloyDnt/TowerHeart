#include "dock_scroll_area.hpp"

#include <QAbstractSpinBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QScrollBar>

namespace th::app {
namespace {

/// Lines of text the area keeps in view at the least.
constexpr int kMinimumLines = 4;

} // namespace

DockScrollArea::DockScrollArea(QWidget* contents, QWidget* parent) : QScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    // the contents keep their width: the area is at least as wide as they are
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWidget(contents);
    // the viewport has no layout, so a change of what the contents ask for
    // reaches the dock only through the area
    contents->installEventFilter(this);
    guardBoxes();
}

void DockScrollArea::guardBoxes()
{
    QList<QWidget*> boxes;
    for (QComboBox* box : widget()->findChildren<QComboBox*>()) {
        boxes.append(box);
    }
    for (QAbstractSpinBox* box : widget()->findChildren<QAbstractSpinBox*>()) {
        boxes.append(box);
    }
    for (QWidget* box : boxes) {
        box->setFocusPolicy(Qt::StrongFocus); // a click or Tab, not the wheel
        box->installEventFilter(this);        // installed once however often it is asked
    }
}

QSize DockScrollArea::sizeHint() const
{
    const QWidget* contents = widget();
    return contents != nullptr ? contents->sizeHint() : QScrollArea::sizeHint();
}

QSize DockScrollArea::minimumSizeHint() const
{
    const QWidget* contents = widget();
    // room for the scroll bar is kept, so the contents are not cut when it shows
    const int width =
        contents != nullptr ? contents->minimumSizeHint().width() + verticalScrollBar()->sizeHint().width() : 0;
    return {width, fontMetrics().height() * kMinimumLines};
}

bool DockScrollArea::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == widget() && event->type() == QEvent::LayoutRequest) {
        updateGeometry();
        guardBoxes(); // a box added since
    }
    // the area also filters its own scroll bars, so a box is told by its class
    if (event->type() == QEvent::Wheel &&
        (qobject_cast<QComboBox*>(watched) != nullptr || qobject_cast<QAbstractSpinBox*>(watched) != nullptr)) {
        const auto* box = static_cast<QWidget*>(watched);
        if (!box->hasFocus()) {
            QCoreApplication::sendEvent(verticalScrollBar(), event);
            return true;
        }
    }
    return QScrollArea::eventFilter(watched, event);
}

} // namespace th::app
