#pragma once

#include "app_settings.hpp"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace th::app {

class AppContext;

/// File > Settings...: the settings of the application in one place - the
/// viewport defaults, the volume, the fields the export dialog starts with and
/// the log level. Apply puts the fields in force and stores them, OK does the
/// same and closes, Cancel closes and leaves whatever Apply already did
/// standing, Restore defaults only fills the fields in.
///
/// Opened with QDialog::open() rather than exec(): exec() runs a loop of its
/// own, which would hold back the rest of the start-up switches and every
/// screenshot the automation takes while it is up.
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(AppContext& context, QWidget* parent = nullptr);

private:
    /// The fields as they stand, ready for AppContext::applySettings().
    [[nodiscard]] AppSettings fields() const;
    void setFields(const AppSettings& settings);
    /// The group of the viewport settings, with its fields made.
    [[nodiscard]] QGroupBox* makeViewportGroup();
    /// Puts the fields in force and stores them.
    void apply();
    /// Paints the colour button with the colour the field holds.
    void refreshColorButton();

    AppContext& m_context;
    QCheckBox* m_grid = nullptr;
    QComboBox* m_msaa = nullptr;
    QLineEdit* m_background = nullptr;
    QPushButton* m_backgroundPick = nullptr;
    QDoubleSpinBox* m_flySpeed = nullptr;
    QCheckBox* m_flyInvertHorizontal = nullptr;
    QCheckBox* m_flyInvertVertical = nullptr;
    QSpinBox* m_volume = nullptr;
    QComboBox* m_exportPreset = nullptr;
    QComboBox* m_exportLayout = nullptr;
    QCheckBox* m_exportOverwrite = nullptr;
    QComboBox* m_logLevel = nullptr;
};

} // namespace th::app
