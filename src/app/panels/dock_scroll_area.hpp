#pragma once

#include <QScrollArea>

namespace th::app {

/// The contents of a dock that can ask for more height than the window has.
/// The docks of one side share the height of the window, and a dock whose
/// contents cannot shrink pushes the window past the bottom of the screen.
/// The area asks for the height of a few lines and scrolls the rest; its width
/// and the size it prefers are those of the contents, so the docks lay out as
/// they would without it while the window is tall enough.
///
/// A combo or spin box inside takes the wheel only while it has the keyboard
/// focus, which a click gives it and a pass of the pointer does not; the wheel
/// over a box without the focus scrolls the area, so scrolling past a box never
/// changes it.
class DockScrollArea : public QScrollArea
{
    Q_OBJECT
public:
    explicit DockScrollArea(QWidget* contents, QWidget* parent = nullptr);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// Puts every combo and spin box of the contents under the rule above.
    void guardBoxes();
};

} // namespace th::app
