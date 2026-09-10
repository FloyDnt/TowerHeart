#pragma once

#include <th/core/asset.hpp>

#include <QIcon>
#include <QSize>

#include <string_view>

class QWidget;

namespace th::app {

/// One svg per AssetKind, drawn for the dark theme only; see
/// resources/icons/kinds. A light theme (5.10) needs its own set or a recolor
/// - the color is one hex value repeated across every file, not a resource
/// any of this reads.
[[nodiscard]] QIcon iconForKind(AssetKind kind);

/// One svg per named menu/toolbar/transport action; see
/// resources/icons/actions. An unknown name returns a null QIcon rather than
/// asserting - a typo should leave a button icon-less, not crash the shell.
[[nodiscard]] QIcon actionIcon(std::string_view name);

/// PM_SmallIconSize of `widget`'s style, as a square size: what a tree, a
/// table and a transport button below ask their icons for, so a HiDPI style
/// scales every one of them together instead of each spot picking its own
/// pixels.
[[nodiscard]] QSize smallIconSize(const QWidget& widget);

} // namespace th::app
