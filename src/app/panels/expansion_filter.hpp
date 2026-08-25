#pragma once

namespace th::app {

/// Restricts a content listing to the base game, the expansion pack, or both.
enum class ExpansionFilter
{
    Any,
    BaseGame,
    Expansion
};

} // namespace th::app
