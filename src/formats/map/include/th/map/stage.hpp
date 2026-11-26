#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// A stage of the story: the states the scripts of a map give its pieces,
// read off their byte code. SetState(piece, n) shows entry 40 + n of the
// states of the piece; the scripts of the Tower named after its map states
// (_S00_Broken to _S04_Jewel) set every piece of the building so, and others
// lay the mistress levels, the upgrades and the private quarters over them.
// No script is run: a site counts when its piece and its number are
// constants, a number through a global the chunk set to a literal included,
// and one that reads its number at run time (GetMetaInt("Buy_...")) sets
// nothing.
namespace th::map {

/// The script API function that sets the state of a piece.
inline constexpr std::string_view kSetState = "SetState";

/// The script API function that reads a meta int of the profile by name.
inline constexpr std::string_view kGetMetaInt = "GetMetaInt";

/// The one that writes it; a write the script makes before a read hides the
/// int given from that read.
inline constexpr std::string_view kSetMetaInt = "SetMetaInt";

/// The one that reads a flag of the profile by name: false where the int of
/// that name is 0, true for any other number (a slot keeps the flags in the
/// table of the ints).
inline constexpr std::string_view kGetMetaBool = "GetMetaBool";

/// The one that writes a flag of the profile. A slot keeps the flags in the
/// table of the ints, so it writes the int of its name too.
inline constexpr std::string_view kSetMetaBool = "SetMetaBool";

/// The meta ints of a profile by name, what GetMetaInt reads: given by hand or
/// read from a save slot.
using MetaInts = std::map<std::string, i32>;

/// "Buy_Throne=3, Buy_Spikes=5": the ints of a command line, split at the
/// commas, a name and a whole number each, the spaces around them dropped. A
/// pair without both, or with a number that is no i32, is refused by its text,
/// a name given twice by its name.
[[nodiscard]] Result<MetaInts> parseMetaInts(std::string_view text);

/// The ints as parseMetaInts reads them, by name: "Buy_Spikes=5, Buy_Throne=3".
[[nodiscard]] std::string metaIntsText(const MetaInts& ints);

/// The SetState calls of one script of item 25.
struct ScriptStates
{
    size_t script = 0; // index into Map::scripts
    std::string name;
    size_t sites = 0;    // SetState calls
    size_t unfolded = 0; // of them, the ones whose piece or number is no constant
    /// Read with the ints given (a script that sets a piece to several numbers
    /// without them): the sites a test the ints do not decide may pass by.
    size_t undecided = 0;
    bool byInts = false;
    /// The meta ints and flags its calls read by a constant name, sorted.
    std::set<std::string> ints;
    /// The numbers the constant sites set, by the script name of the piece.
    std::map<std::string, std::set<int>> pieces;

    /// A script a stage is made of: it sets a piece, and no piece to two
    /// numbers. One that chooses by what the player owns (the vault by the
    /// gold, eight numbers) is none.
    [[nodiscard]] bool stage() const;
};

/// Every script of item 25 that calls SetState, in the order of the item; a
/// script whose byte code does not parse calls nothing. With `ints`, a script
/// that is no stage without them and reads a meta int or flag is read again: its tests
/// are decided where they compare constants and those ints (script::reachOf),
/// a site no path reaches sets nothing, a site some path passes by is
/// undecided, and the number GetMetaInt(name) gives at a site is the int;
/// GetMetaBool(name) gives false where the int is 0 and true for any other, a
/// name not given is not known. Where every site that names a piece runs on
/// every path and one follows the other on every path, the last number stands,
/// as a run leaves it; a piece a site that may run or not names, or any piece
/// where a site names its piece at run time, keeps every number. A read
/// through a name the chunk itself writes (`function GetMetaInt(n) return 5
/// end`) is no read of the engine and is not known. A read takes the int only where no write of the table can run
/// before it on any path, nor one in a nested function: a SetMetaInt or SetMetaBool of its name or of a name read at
/// run time, or a call whose function is not known at the call (it may be either), a global the chunk itself gives
/// anything but a function it makes among them (`Alias = SetMetaInt`); else it is not known. A global function the
/// chunk does not make is taken to write nothing, one given through the table of globals (_G, setfenv) is not followed,
/// and a function the chunk makes writes by its own calls. The ints are those given for every script of a stage: a
/// script that writes one does not change what the next one reads. The sites of nested functions are undecided. Every
/// other script reads as it does without ints. SetState taken as a value (given to a global or a local, handed to a
/// call, a table or a return: script::globalValueReads) may set any piece anywhere: each such read is a site whose
/// piece and number are read at run time, and no piece of that chunk takes the last of its numbers.
[[nodiscard]] std::vector<ScriptStates> scriptStates(const Map& map, const MetaInts& ints = {});

/// The scripts of scriptStates that a stage is made of, in the order a stage
/// is laid in, a base before what is laid over it: the more pieces a script
/// sets the earlier it stands, by name (the order of its bytes) between two
/// that set as many.
[[nodiscard]] std::vector<ScriptStates> stageScripts(const Map& map, const MetaInts& ints = {});

/// The names of `scripts` in the order a reader looks for them: the order of
/// the bytes of the name, so the stages of the Tower read top to bottom from
/// _S00_Broken to _S04_Jewel.
[[nodiscard]] std::vector<std::string> stageNamesByName(const std::vector<ScriptStates>& scripts);

/// The scripts `checked` in the order they are laid: the order of `laid`
/// (stageScripts), a name it lacks after the others in the order given.
[[nodiscard]] std::vector<std::string> layStage(const std::vector<ScriptStates>& laid,
                                                const std::vector<std::string>& checked);

/// The state a stage gives one entity, and which of its scripts gave it.
struct PieceState
{
    int state = 0;
    size_t script = 0; // index into StageStates::scripts

    friend bool operator==(const PieceState&, const PieceState&) = default;
};

/// A SetState site of a stage that sets nothing: its piece or its number is
/// read at run time, or a test the ints do not decide may pass it by.
struct UnfoldedSite
{
    std::string script;
    i32 line = 0;     // source line, 0 when the chunk keeps none
    std::string call; // the call as one line of source
};

/// The states a list of scripts gives the entities of a map.
struct StageStates
{
    std::vector<std::string> scripts; // in the order they were applied
    /// By entity id: every entity carrying a piece name a script set, the
    /// later script winning a piece both set.
    std::unordered_map<u32, PieceState> pieces;
    std::vector<UnfoldedSite> unfolded;
    /// The sites of the scripts read with the ints that a test they leave
    /// open may pass by.
    std::vector<UnfoldedSite> undecided;
    /// Piece names the scripts set that no entity of the map carries, sorted.
    std::vector<std::string> missing;
    /// The meta ints the stage was laid with, and the ints and flags its
    /// scripts read that were not given, sorted.
    MetaInts ints;
    std::vector<std::string> missingInts;

    [[nodiscard]] const PieceState* find(u32 entityId) const;
    /// The state the stage gives an entity, `otherwise` for one it sets none of.
    [[nodiscard]] int stateOf(u32 entityId, int otherwise) const;
    /// The state an entity is drawn in: the one the stage gives it, else
    /// `viewState` for a structure piece and none for a destructible prop,
    /// which keeps the model of its template until a script sets its state.
    [[nodiscard]] std::optional<int> shownState(const Entity& entity, int viewState) const;
};

/// Applies the scripts named, in order, each read with `ints` as scriptStates
/// reads it. Refused by name: a script the map does not hold, and one that is
/// no stage (ScriptStates::stage).
[[nodiscard]] Result<StageStates> stageStates(const Map& map, const std::vector<std::string>& scripts,
                                              const MetaInts& ints = {});

/// "_S03_Fixed, _S03_M01_Lvl1" -> the two names: the scripts of a stage as one
/// argument of a command line, split at the commas, the spaces around each name
/// dropped and an empty name left out.
[[nodiscard]] std::vector<std::string> splitStageNames(std::string_view text);

} // namespace th::map
