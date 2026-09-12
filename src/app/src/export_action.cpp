#include "export_action.hpp"

#include "app_context.hpp"
#include "app_settings.hpp"

#include <th/core/file.hpp>
#include <th/export/export_preset.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

namespace th::app {

namespace {

constexpr const char* kCustomPreset = "Custom";

} // namespace

void exportAssetsWithDialog(QWidget* parent, AppContext& context, std::vector<AssetRef> assets)
{
    if (assets.empty()) {
        return;
    }
    QString start;
    if (context.project()) {
        start = QString::fromStdString(file::toUtf8(context.project()->outputDir));
    }
    // the fields start on what the last export used; the settings dialog shows
    // and edits the same three values
    const AppSettings& stored = context.settings();

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Export"));

    auto* preset = new QComboBox;
    for (const std::string& name : exporter::exportPresetNames()) {
        preset->addItem(QString::fromStdString(name));
    }
    if (const int index = preset->findText(QString::fromStdString(stored.exportPreset)); index >= 0) {
        preset->setCurrentIndex(index);
    }
    preset->setToolTip(QStringLiteral("Model format, embedded textures and animations this export writes"));

    auto* folder = new QLineEdit(start);
    folder->setToolTip(QStringLiteral("Folder the export writes into"));
    auto* browse = new QPushButton(QStringLiteral("..."));
    browse->setToolTip(QStringLiteral("Pick a folder"));
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, folder]() {
        const QString dir =
            QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Export to folder"), folder->text());
        if (!dir.isEmpty()) {
            folder->setText(dir);
        }
    });
    auto* folderRow = new QHBoxLayout;
    folderRow->addWidget(folder, 1);
    folderRow->addWidget(browse);

    auto* mirror = new QRadioButton(QStringLiteral("Mirror the installation"));
    mirror->setToolTip(QStringLiteral("One folder per pack and map, the way the game lays them out"));
    auto* flat = new QRadioButton(QStringLiteral("Flat: every file in one folder"));
    flat->setToolTip(QStringLiteral("Every exported file next to the others, name collisions numbered apart"));
    mirror->setChecked(stored.exportLayout == exporter::ExportLayout::Mirror);
    flat->setChecked(stored.exportLayout == exporter::ExportLayout::Flat);
    auto* layoutColumn = new QVBoxLayout;
    layoutColumn->addWidget(mirror);
    layoutColumn->addWidget(flat);

    auto* overwrite = new QCheckBox(QStringLiteral("Overwrite files already there"));
    overwrite->setChecked(stored.exportOverwrite);
    overwrite->setToolTip(QStringLiteral("Replace a file this export would otherwise skip"));

    // a preset picks the model format, whether its textures embed and which
    // clips a model carries; none of the named presets ask for Flat, so
    // picking one also settles the layout back to Mirror the way Blender's
    // definition spells out - "Custom" leaves both alone
    QObject::connect(preset, &QComboBox::currentTextChanged, &dialog, [mirror](const QString& name) {
        if (name != QString::fromLatin1(kCustomPreset)) {
            mirror->setChecked(true);
        }
    });

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Preset"), preset);
    form->addRow(QStringLiteral("Folder"), folderRow);
    form->addRow(QStringLiteral("Layout"), layoutColumn);
    form->addRow(QString(), overwrite);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Start the export"));
    box->button(QDialogButtonBox::Cancel)->setToolTip(QStringLiteral("Close without exporting"));
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto* root = new QVBoxLayout(&dialog);
    root->addLayout(form);
    root->addWidget(box);

    if (dialog.exec() != QDialog::Accepted || folder->text().isEmpty()) {
        return;
    }

    const std::string presetName = preset->currentText().toStdString();
    const exporter::ExportLayout layout =
        flat->isChecked() ? exporter::ExportLayout::Flat : exporter::ExportLayout::Mirror;

    AppSettings used = context.settings();
    used.exportPreset = presetName;
    used.exportLayout = layout;
    used.exportOverwrite = overwrite->isChecked();
    context.applySettings(used, true);

    exporter::ExportOptions options;
    options.outputDir = file::fromUtf8(folder->text().toStdString());
    options.overwrite = overwrite->isChecked();
    if (presetName != kCustomPreset) {
        const Result<exporter::ExportOptions> withPreset = exporter::applyPreset(presetName, options);
        if (withPreset) {
            options = *withPreset;
        }
    }

    context.exportAssets(std::move(assets), std::move(options), layout);
}

} // namespace th::app
