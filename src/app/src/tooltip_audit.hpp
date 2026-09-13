#pragma once

namespace th::app {

/// Writes a log line for every QAction and every QAbstractButton, QComboBox,
/// QLineEdit, QAbstractSlider and QAbstractSpinBox of every top level window
/// that carries no real tooltip, and a final count. A QAction with none set
/// still answers QAction::toolTip() with its own text (Qt's own fallback), so
/// it counts as missing when the tooltip is exactly that text with the
/// mnemonic ampersand stripped; the widget classes have no such fallback, so
/// an empty toolTip() is enough. Neither a Qt-free test nor a PrintWindow
/// screenshot can see a tooltip, which is why this walks the live window
/// instead - the --audit tooltips switch calls it once the rest of the
/// switches have run. Returns the count it logs.
int auditTooltips();

} // namespace th::app
