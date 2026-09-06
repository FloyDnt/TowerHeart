#include "export_action.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>

#include <QFileDialog>
#include <QString>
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
    const QString folder = QFileDialog::getExistingDirectory(parent, QStringLiteral("Export to folder"), start);
    if (folder.isEmpty()) {
        return;
    }
    context.exportAssets(std::move(assets), file::fromUtf8(folder.toStdString()));
}

} // namespace th::app
