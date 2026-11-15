#include "toast_stack.hpp"

#include "theme.hpp"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace th::app {

namespace {

constexpr int kMargin = 16;
constexpr int kWidth = 320;
constexpr int kTickMs = 250;
constexpr const char* kErrorBar = "#ff6b6b"; // the console's own error colour (5.7)

} // namespace

ToastStack::ToastStack(QWidget* parent) : QWidget(parent)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setFixedWidth(kWidth);
    hide();

    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(8);

    if (parent) {
        parent->installEventFilter(this);
    }

    m_timer = new QTimer(this);
    m_timer->setInterval(kTickMs);
    connect(m_timer, &QTimer::timeout, this, [this]() {
        m_queue.tick(ToastClock::now());
        rebuild();
    });
    m_timer->start();
}

void ToastStack::push(ToastKind kind, const QString& title, const QString& text, const QStringList& actions,
                      const QStringList& targets)
{
    Toast toast;
    toast.kind = kind;
    toast.title = title.toStdString();
    toast.text = text.toStdString();
    toast.actions.reserve(static_cast<std::size_t>(actions.size()));
    for (const QString& action : actions) {
        toast.actions.push_back(action.toStdString());
    }
    toast.targets.reserve(static_cast<std::size_t>(targets.size()));
    for (const QString& target : targets) {
        toast.targets.push_back(target.toStdString());
    }
    m_queue.push(std::move(toast), ToastClock::now());
    rebuild();
}

void ToastStack::rebuild()
{
    const std::vector<Toast> visible = m_queue.visible();

    std::vector<std::pair<quint64, int>> signature;
    signature.reserve(visible.size());
    for (const Toast& toast : visible) {
        signature.emplace_back(toast.id, toast.count);
    }
    if (signature == m_lastBuilt) {
        return;
    }
    m_lastBuilt = signature;

    while (QLayoutItem* item = m_layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_frames.clear();

    for (const Toast& toast : visible) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("toastFrame"));
        const QString bar = toast.kind == ToastKind::Error ? QString::fromLatin1(kErrorBar) : ThemeColors::accent();
        frame->setStyleSheet(QStringLiteral("QFrame#toastFrame { background: %1; border: 1px solid %2; "
                                            "border-left: 3px solid %3; border-radius: 4px; }")
                                 .arg(ThemeColors::panel(), ThemeColors::border(), bar));
        frame->installEventFilter(this);
        m_frames.emplace(frame, toast.id);
        const quint64 id = toast.id;

        auto* frameLayout = new QVBoxLayout(frame);
        frameLayout->setContentsMargins(10, 8, 10, 8);
        frameLayout->setSpacing(4);

        auto* head = new QHBoxLayout;
        QString titleText = QString::fromStdString(toast.title);
        if (toast.count > 1) {
            titleText += QStringLiteral(" (%1)").arg(toast.count);
        }
        auto* titleLabel = new QLabel(titleText, frame);
        titleLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
        auto* close = new QPushButton(QStringLiteral("×"), frame); // multiplication sign, used as a close mark
        close->setFlat(true);
        close->setFixedSize(20, 20);
        close->setCursor(Qt::PointingHandCursor);
        connect(close, &QPushButton::clicked, this, [this, id]() { dismiss(id); });
        head->addWidget(titleLabel, 1);
        head->addWidget(close);
        frameLayout->addLayout(head);

        auto* textLabel = new QLabel(QString::fromStdString(toast.text), frame);
        textLabel->setWordWrap(true);
        textLabel->setStyleSheet(QStringLiteral("color: %1;").arg(ThemeColors::textMuted()));
        frameLayout->addWidget(textLabel);

        if (!toast.actions.empty()) {
            auto* buttons = new QHBoxLayout;
            buttons->addStretch(1);
            for (size_t i = 0; i < toast.actions.size(); ++i) {
                const std::string& action = toast.actions[i];
                const QString target = i < toast.targets.size() ? QString::fromStdString(toast.targets[i]) : QString();
                auto* button = new QPushButton(QString::fromStdString(action), frame);
                connect(button, &QPushButton::clicked, this, [this, id, action, target]() {
                    emit actionTriggered(id, QString::fromStdString(action), target);
                });
                buttons->addWidget(button);
            }
            frameLayout->addLayout(buttons);
        }

        m_layout->addWidget(frame);
        // a box layout treats a hidden item as zero-sized when it sums up its
        // own sizeHint(); a widget just added to an already-visible parent is
        // not shown yet on its own, and setVisible() below is a no-op because
        // the stack was visible already - explicitly showing the frame here is
        // what makes the second and later toasts count towards the stack's
        // height instead of collapsing it to nothing
        frame->show();
    }

    setVisible(!visible.empty());
    reposition();
}

void ToastStack::reposition()
{
    if (!parentWidget()) {
        return;
    }
    adjustSize();
    const QSize area = parentWidget()->size();
    const int x = area.width() - width() - kMargin;
    const int y = area.height() - height() - kMargin;
    move(std::max(0, x), std::max(0, y));
    raise();
}

void ToastStack::dismiss(quint64 id)
{
    m_queue.dismiss(id, ToastClock::now());
    rebuild();
}

bool ToastStack::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget()) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
            reposition();
        }
        return QWidget::eventFilter(watched, event);
    }
    const auto found = m_frames.find(qobject_cast<QWidget*>(watched));
    if (found == m_frames.end()) {
        return QWidget::eventFilter(watched, event);
    }
    const quint64 id = found->second;
    switch (event->type()) {
    case QEvent::Enter: m_queue.hold(id, true, ToastClock::now()); break;
    case QEvent::Leave: m_queue.hold(id, false, ToastClock::now()); break;
    case QEvent::MouseButtonRelease: dismiss(id); break;
    default: break;
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace th::app
