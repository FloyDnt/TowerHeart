#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// Where the entities of a map stand, what they draw and which pack holds it:
// arithmetic and lookups over the records alone, free of any renderer, so
// that a viewport and an exporter place a map the same way.

namespace th::map {

/// Field 11 of an entity that names no template.
inline constexpr u32 kNoTemplateId = 0xFFFFFFFFu;

/// What one entity of a map becomes in a scene.
enum class EntityPlacement : u8
{
    Model,   // its template names a drawable record some pack of the installation holds
    Marker,  // it names none, but it stands somewhere, so a marker can take its place
    Skipped, // it has no place in the world at all
};

/// Sorts one entity into the three. `tpl` is the template its field 11 names,
/// null when no pack carries that id, and `modelFound` says whether a pack
/// holds the record the template names.
///
/// An entity without a position is skipped whatever else it carries: the logic
/// records of a map (sides, squads, script agents) are of that kind, and there
/// is nowhere to put a marker for them.
[[nodiscard]] EntityPlacement placementOf(const Entity& entity, const ObjectTemplate* tpl, bool modelFound);

/// The model an entity of `tpl` is drawn with in `state`: the model of that
/// state for a template whose field 70 lists states (stateModel), the model of
/// the template for every other one. With no state (a destructible prop no
/// stage gives one: 143 of the props a map opens with list the states of a
/// barrel beside a pumpkin or a sign of their own) the model of the template.
/// The stand-in (kStateStandIn) is none, with a list or without one: no grey
/// box of it stands anywhere in the game. Empty for none.
[[nodiscard]] std::string drawnModel(const ObjectTemplate& tpl, std::optional<int> state);

/// The stand-in where drawnModel draws nothing because the piece links it in
/// `state` (field 50 or 31, or the link of the state): what the helper boxes
/// shown draw in its place. Empty for every other piece.
[[nodiscard]] std::string standInModel(const ObjectTemplate& tpl, std::optional<int> state);

/// One state the structure pieces of a map are shown in, and how many of the
/// placed pieces whose template lists states have a model in it.
struct StateCount
{
    int state = 0;
    size_t pieces = 0;

    friend bool operator==(const StateCount&, const StateCount&) = default;
};

/// The states the placed structure pieces of `map` whose template lists states
/// (kind 80; the destructible props take a state from a stage alone) are
/// offered in: state 0 and every other state in which such a piece links a
/// chunk whose model is not the one it draws in state 0 (stateModel; the
/// stand-in, which draws nothing, is another), in order, each with the count of
/// the pieces that have a model in it. Empty when that leaves state 0 alone, as
/// on a map whose links past state 0 all name the model of state 0.
[[nodiscard]] std::vector<StateCount> structureStateCounts(const Map& map, const TemplateIndex& templates);

/// Is `modelChunk` one of the stand-in models the map editor draws for
/// entities that have no shape of their own? Two namespaces of the
/// installation hold nothing else: MAPEDITOR (the point light, the trigger
/// eye, the waypoint and minion signs, the fog and effect markers, the sound
/// spheres) and WNBLOCKERS (the boxes that block minion navigation). The
/// packs of the game name those records from templates of their own, so the
/// pack a template was read from does not tell them apart - the record they
/// draw does.
[[nodiscard]] bool isEditorHelperModel(const std::string& modelChunk);

/// Scale one entity is placed at: the range of its template sampled by its
/// seed byte, `min + (max - min) * seed / 255`. An entity without a seed keeps
/// the plain size of the model, clamped into the range of the template.
[[nodiscard]] f32 instanceScale(const ObjectTemplate& tpl, const Entity& entity);

/// Height of the ground of `terrain` under the point (x, z): the heights of
/// the four cells around it blended bilinearly, which is where the game puts
/// an entity standing on the terrain (one cell is one unit on both axes, cell
/// (i, j) stands at x = i, z = j). A point off the grid takes the height of
/// the nearest edge; a map without a usable grid answers zero.
[[nodiscard]] f32 groundHeight(const Terrain& terrain, f32 x, f32 z);

/// Instance matrix of one entity: its position and rotation with `scale` on
/// top, T * R * S, in the row-vector form of the project (translation in the
/// last row). The quaternion of the file is read the way the bone records are
/// read - it describes the row-vector rotation - so the upper 3x3 is that
/// rotation scaled, and a column-vector reader wants the transpose.
[[nodiscard]] Mat4 instanceMatrix(const Entity& entity, f32 scale);

/// The pack a map should read the drawable record `chunk` from: the
/// environment pack of the map when that pack holds the record, otherwise the
/// first pack by sorted path. Copies of one template point at their own
/// pack's copy of the geometry, and the map loaded that pack for a reason.
/// Null when no pack of the installation holds the record; `fromEnvironment`
/// may be null and otherwise says which of the two answers came back.
[[nodiscard]] const std::filesystem::path* modelPackFor(const TemplateIndex& templates,
                                                        const std::filesystem::path& environmentPack,
                                                        const std::string& chunk, bool* fromEnvironment = nullptr);

/// The pack files of the resource table of `map` (item 32), in table order:
/// the packs the game loads for the map and resolves its global ids among.
/// Matched by file stem, because the table stores ".rpk" names for what ships
/// as ".prp"; a name no pack of the installation carries is left out.
[[nodiscard]] std::vector<std::filesystem::path> packsOfResourceTable(const Map& map, const TemplateIndex& templates);

/// Pack files worth searching for the global id `id` of `map`, in order. The
/// pack the high bits of an id name is only the first guess: pack ids collide
/// across an installation (TemplateIndex keeps one file per id) and a few
/// records live as copies in a pack of another id, so the packs of the
/// resource table follow it.
[[nodiscard]] std::vector<std::filesystem::path> packsForGlobalId(const Map& map, const TemplateIndex& templates,
                                                                  u32 id);

} // namespace th::map
