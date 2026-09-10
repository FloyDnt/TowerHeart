#pragma once

#include <th/core/asset.hpp>

#include <vector>

class QWidget;

namespace th::app {

class AppContext;

/// Asks for the output folder and starts the export of `assets` as a tracked
/// job. Shared by the File menu and the context menu of the asset browser, so
/// both take the same route into the pipeline. Does nothing when the list is
/// empty or the folder dialog is dismissed; the folder of the open project is
/// what the dialog starts on.
void exportAssetsWithDialog(QWidget* parent, AppContext& context, std::vector<AssetRef> assets);

} // namespace th::app
