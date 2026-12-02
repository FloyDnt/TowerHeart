#include "settings_dialog.hpp"

#include "app_context.hpp"

#include <th/export/export_preset.hpp>

#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QVariant>

#include <array>

namespace th::app {
namespace {

constexpr std::array<log::Level, 5> kLevels{log::Level::Trace, log::Level::Debug, log::Level::Info, log::Level::Warning,
                                            log::Level::Error};

constexpr std::array<exporter::ExportLayout, 2> kLayouts{exporter::ExportLayout::Mirror, exporter::ExportLayout::Flat};

QString msaaLabel(int samples)
{
    return samples == 0 ? QStringLiteral("Off") : QStringLiteral("%1x").arg(samples);
}

QString layoutLabel(exporter::ExportLayout layout)
{
    return layout == exporter::ExportLayout::Flat ? QStringLiteral("Flat: every file in one folder")
                                                  : QStringLiteral("Mirror the installation");
}

/// Selects the item carrying `value` as its data, leaving the box alone when
/// no item does.
void selectData(QComboBox* box, const QVariant& value)
{
    if (const int index = box->findData(value); index >= 0) {
        box->setCurrentIndex(index);
    }
}

} // namespace

SettingsDialog::SettingsDialog(AppContext& context, QWidget* parent) : QDialog(parent), m_context(context)
{
    setWindowTitle(QStringLiteral("Settings"));

    QGroupBox* viewportGroup = makeViewportGroup();

    m_volume = new QSpinBox;
    m_volume->setRange(kVolumeMin, kVolumeMax);
    m_volume->setSuffix(QStringLiteral(" %"));
    m_volume->setToolTip(QStringLiteral("Volume the sound and video documents open with"));
    auto* soundForm = new QFormLayout;
    soundForm->addRow(QStringLiteral("Volume"), m_volume);
    auto* soundGroup = new QGroupBox(QStringLiteral("Sound"));
    soundGroup->setLayout(soundForm);

    m_exportPreset = new QComboBox;
    for (const std::string& name : exporter::exportPresetNames()) {
        m_exportPreset->addItem(QString::fromStdString(name), QString::fromStdString(name));
    }
    m_exportPreset->setToolTip(QStringLiteral("Preset the export dialog opens on"));
    m_exportLayout = new QComboBox;
    for (const exporter::ExportLayout layout : kLayouts) {
        m_exportLayout->addItem(layoutLabel(layout), static_cast<int>(layout));
    }
    m_exportLayout->setToolTip(QStringLiteral("Layout the export dialog opens on"));
    m_exportOverwrite = new QCheckBox(QStringLiteral("Overwrite files already there"));
    m_exportOverwrite->setToolTip(QStringLiteral("Whether the export dialog opens with overwrite already checked"));
    auto* exportForm = new QFormLayout;
    exportForm->addRow(QStringLiteral("Preset"), m_exportPreset);
    exportForm->addRow(QStringLiteral("Layout"), m_exportLayout);
    exportForm->addRow(QString(), m_exportOverwrite);
    // the export dialog opens on these and writes back what was used, so this
    // group is the last export rather than a separate set of wishes
    auto* exportGroup = new QGroupBox(QStringLiteral("Export"));
    exportGroup->setLayout(exportForm);

    m_logLevel = new QComboBox;
    for (const log::Level level : kLevels) {
        m_logLevel->addItem(QString::fromLatin1(log::levelName(level)), static_cast<int>(level));
    }
    m_logLevel->setToolTip(QStringLiteral("Lowest level the console and the log file keep"));
    auto* logForm = new QFormLayout;
    logForm->addRow(QStringLiteral("Minimum level"), m_logLevel);
    auto* logGroup = new QGroupBox(QStringLiteral("Logging"));
    logGroup->setLayout(logForm);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply |
                                     QDialogButtonBox::RestoreDefaults);
    box->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Apply these settings and close"));
    box->button(QDialogButtonBox::Cancel)
        ->setToolTip(QStringLiteral("Close without applying anything Apply did not already"));
    box->button(QDialogButtonBox::Apply)->setToolTip(QStringLiteral("Put these settings in force and store them"));
    box->button(QDialogButtonBox::RestoreDefaults)
        ->setToolTip(QStringLiteral("Fill the fields with their defaults; Apply or OK still has to put them in force"));
    connect(box, &QDialogButtonBox::accepted, this, [this]() {
        apply();
        accept();
    });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &SettingsDialog::apply);
    // the defaults reach the fields, not the application: they take effect on
    // the next Apply or OK
    connect(box->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this,
            [this]() { setFields(settingsDefaults()); });

    auto* root = new QVBoxLayout(this);
    root->addWidget(viewportGroup);
    root->addWidget(soundGroup);
    root->addWidget(exportGroup);
    root->addWidget(logGroup);
    root->addStretch(1);
    root->addWidget(box);

    setFields(m_context.settings());
}

QGroupBox* SettingsDialog::makeViewportGroup()
{
    m_grid = new QCheckBox(QStringLiteral("Show the reference grid"));
    m_grid->setToolTip(QStringLiteral("Reference grid; its step follows the size of the open model"));

    m_msaa = new QComboBox;
    for (const int samples : msaaSampleCounts()) {
        m_msaa->addItem(msaaLabel(samples), samples);
    }
    m_msaa->setToolTip(QStringLiteral("Multisample anti-aliasing"));

    m_background = new QLineEdit;
    m_background->setMaxLength(7);
    m_background->setToolTip(QStringLiteral("Clear colour of the viewport as #rrggbb"));
    m_backgroundPick = new QPushButton(QStringLiteral("..."));
    m_backgroundPick->setToolTip(QStringLiteral("Pick a colour"));
    connect(m_backgroundPick, &QPushButton::clicked, this, [this]() {
        const QColor chosen =
            QColorDialog::getColor(QColor(m_background->text()), this, QStringLiteral("Background Color"));
        if (chosen.isValid()) {
            m_background->setText(chosen.name(QColor::HexRgb));
            refreshColorButton();
        }
    });
    connect(m_background, &QLineEdit::textChanged, this, [this]() { refreshColorButton(); });
    auto* backgroundRow = new QHBoxLayout;
    backgroundRow->addWidget(m_background, 1);
    backgroundRow->addWidget(m_backgroundPick);

    m_flySpeed = new QDoubleSpinBox;
    m_flySpeed->setRange(static_cast<double>(kFlySpeedMin), static_cast<double>(kFlySpeedMax));
    m_flySpeed->setDecimals(1);
    m_flySpeed->setSuffix(QStringLiteral(" units/s"));
    m_flySpeed->setToolTip(QStringLiteral("Base speed of the fly camera, before the Shift boost"));
    m_flyInvertHorizontal = new QCheckBox(QStringLiteral("Invert the fly look left and right"));
    m_flyInvertHorizontal->setToolTip(
        QStringLiteral("On: a drag to the right with the right button turns the fly camera to the left"));
    m_flyInvertVertical = new QCheckBox(QStringLiteral("Invert the fly look up and down"));
    m_flyInvertVertical->setToolTip(QStringLiteral("On: a drag up with the right button turns the fly camera down"));

    auto* viewportForm = new QFormLayout;
    viewportForm->addRow(QString(), m_grid);
    viewportForm->addRow(QStringLiteral("MSAA"), m_msaa);
    viewportForm->addRow(QStringLiteral("Background"), backgroundRow);
    viewportForm->addRow(QStringLiteral("Fly speed"), m_flySpeed);
    viewportForm->addRow(QString(), m_flyInvertHorizontal);
    viewportForm->addRow(QString(), m_flyInvertVertical);
    auto* viewportGroup = new QGroupBox(QStringLiteral("Viewport"));
    viewportGroup->setLayout(viewportForm);
    return viewportGroup;
}

AppSettings SettingsDialog::fields() const
{
    AppSettings settings = m_context.settings();
    settings.gridVisible = m_grid->isChecked();
    settings.msaaSamples = m_msaa->currentData().toInt();
    settings.background = m_background->text().toStdString();
    settings.flySpeed = static_cast<float>(m_flySpeed->value());
    settings.flyInvertHorizontal = m_flyInvertHorizontal->isChecked();
    settings.flyInvertVertical = m_flyInvertVertical->isChecked();
    settings.soundVolume = m_volume->value();
    settings.exportPreset = m_exportPreset->currentData().toString().toStdString();
    settings.exportLayout = static_cast<exporter::ExportLayout>(m_exportLayout->currentData().toInt());
    settings.exportOverwrite = m_exportOverwrite->isChecked();
    settings.logLevel = static_cast<log::Level>(m_logLevel->currentData().toInt());
    return settings;
}

void SettingsDialog::setFields(const AppSettings& settings)
{
    m_grid->setChecked(settings.gridVisible);
    selectData(m_msaa, settings.msaaSamples);
    m_background->setText(QString::fromStdString(settings.background));
    m_flySpeed->setValue(static_cast<double>(settings.flySpeed));
    m_flyInvertHorizontal->setChecked(settings.flyInvertHorizontal);
    m_flyInvertVertical->setChecked(settings.flyInvertVertical);
    m_volume->setValue(settings.soundVolume);
    selectData(m_exportPreset, QString::fromStdString(settings.exportPreset));
    selectData(m_exportLayout, static_cast<int>(settings.exportLayout));
    m_exportOverwrite->setChecked(settings.exportOverwrite);
    selectData(m_logLevel, static_cast<int>(settings.logLevel));
    refreshColorButton();
}

void SettingsDialog::apply()
{
    m_context.applySettings(fields(), true);
    // a value the settings had to pull back into range belongs on screen too
    setFields(m_context.settings());
}

void SettingsDialog::refreshColorButton()
{
    const QColor color(m_background->text());
    // the type selector is needed, not a bare declaration: the application
    // wide sheet styles QPushButton, and a widget sheet only outranks it with
    // a selector of the same weight
    m_backgroundPick->setStyleSheet(
        color.isValid() ? QStringLiteral("QPushButton { background-color: %1; }").arg(color.name(QColor::HexRgb))
                        : QString());
}

} // namespace th::app
