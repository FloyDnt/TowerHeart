#pragma once

#include <QColor>
#include <QString>
#include <QWidget>

namespace th::app {

/// What a playing cutscene lays over the picture of the viewport: the colour
/// of a fade and the line being spoken. A child widget above the GL surface
/// rather than text drawn by the renderer, so neither touches the state of
/// the other.
class CutsceneOverlay : public QWidget
{
    Q_OBJECT
public:
    explicit CutsceneOverlay(QWidget* parent = nullptr);

    /// `cover` 0..1 of `color` over the whole picture and `line` as a
    /// subtitle at the bottom; a cover of zero and no line hide the widget.
    void present(float cover, const QColor& color, const QString& line);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    float m_cover = 0.0f;
    QColor m_color;
    QString m_line;
};

} // namespace th::app
