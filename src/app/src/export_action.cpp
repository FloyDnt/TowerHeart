#include "export_action.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>

#include <QCheckBox>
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

void exportAssetsWithDialog(QWidget* parent, AppContext& context, std::vector<AssetRef> assets)
{
    if (assets.empty()) {
        return;
    }
    QString start;
    if (context.project()) {
        start = QString::fromStdString(file::toUtf8(context.project()->outputDir));
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Export"));

    auto* folder = new QLineEdit(start);
    auto* browse = new QPushButton(QStringLiteral("..."));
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
    auto* flat = new QRadioButton(QStringLiteral("Flat: every file in one folder"));
    mirror->setChecked(true);
    auto* layoutColumn = new QVBoxLayout;
    layoutColumn->addWidget(mirror);
    layoutColumn->addWidget(flat);

    auto* overwrite = new QCheckBox(QStringLiteral("Overwrite files already there"));
    overwrite->setChecked(true);

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Folder"), folderRow);
    form->addRow(QStringLiteral("Layout"), layoutColumn);
    form->addRow(QString(), overwrite);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto* root = new QVBoxLayout(&dialog);
    root->addLayout(form);
    root->addWidget(box);

    if (dialog.exec() != QDialog::Accepted || folder->text().isEmpty()) {
        return;
    }

    context.exportAssets(std::move(assets), file::fromUtf8(folder->text().toStdString()),
                         flat->isChecked() ? exporter::ExportLayout::Flat : exporter::ExportLayout::Mirror,
                         overwrite->isChecked());
}

} // namespace th::app
