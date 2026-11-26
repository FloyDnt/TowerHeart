#pragma once

#include "texture_frame.hpp"

#include <th/core/asset.hpp>
#include <th/core/types.hpp>
#include <th/lab/texture_forms.hpp>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace th::app {

/// The viewers of the centre of the window, one of each: a model and a map share
/// the viewport, a sound action is listed by the sound document.
enum class Viewer
{
    Viewport,
    Texture,
    Sound,
    Video,
    Script,
    Xml,
    Window
};

/// The viewer of an asset of that kind of the catalog; none for a kind no
/// document reads. A script or an XML block is no kind of the catalog: its key
/// says what it is.
[[nodiscard]] std::optional<Viewer> viewerOf(AssetKind kind);

/// What a read of a switch made of it: the values, and a line for each entry it
/// could not read, which the caller reports before it applies the rest.
template <typename State>
struct ReadState
{
    State state;
    std::vector<std::string> problems;
};

/// How the texture document shows a picture. The --texture switch fills what it
/// names; a tab put aside fills all of it. Whatever is set lands on the next
/// picture the document shows.
struct TextureState
{
    std::optional<TextureChannels> channel;
    std::optional<int> face;
    std::optional<int> mip;
    /// 1 is a texel per pixel; absent, the picture is fitted to the canvas, as an
    /// opened picture is.
    std::optional<float> zoom;
    /// The top left of the frame in the canvas at that zoom: where it was
    /// scrolled to; absent, the zoom keeps the middle of the canvas.
    std::optional<std::array<double, 2>> origin;
    /// The picture the document offers to the texture once it shows it, as
    /// the --texture switch names it: "@<file>" a picture file, "<file>|<chunk>"
    /// a texture of the game; confirm makes the step without the question.
    std::optional<std::string> replace;
    bool confirm = false;
    /// What the replace asks beyond keeping the record as it is: "size=picture",
    /// "format=dxt5", "levels=whole|top", "normal=turn".
    lab::TextureForm form;
    /// The picture goes to a texture added beside the open one under this name.
    std::optional<std::string> add;
};

/// "channel=rgb|r|g|b|a", "face=3", "mip=2", "zoom=800" or "zoom=fit",
/// "replace=@<file>" or "replace=<file>|<chunk>" (six "@<file>" joined by "|"
/// for the faces of a cube map, +X to -Z), the words of a form, "add=<name>"
/// and "confirm=1", comma separated, as the --texture switch spells them.
[[nodiscard]] ReadState<TextureState> readTextureSwitch(std::string_view settings);

/// How the window document shows a window. The --window switch fills what it
/// names; a tab put aside fills all of it. It lands on the next window the
/// document shows.
struct WindowState
{
    /// The control selected: its walk from the window record or from the top
    /// of the pack, or its name (the first control of that name in file order).
    std::optional<std::string> select;
    /// The language of the texts, by its place among the five of the game
    /// (0 English ... 4 Italian).
    std::optional<int> language;
    /// The controls whose record does not mark them visible are drawn.
    std::optional<bool> hidden;
    /// The scale of the design space on the canvas; absent, the window fits.
    std::optional<float> zoom;
    std::optional<std::array<double, 2>> origin;
    /// A picture file drawn behind the window over the design space (a frame
    /// of the game to lay the window on); kept while the tab is, not between
    /// sessions.
    std::optional<std::string> backdrop;
    /// The edits the --window switch makes once the window shows, in order,
    /// each waiting for the step before it to land; a tab put aside carries
    /// none. "move" <x>:<y> and "size" <width>:<height> of the control
    /// selected inside its parent, "picture" <field>:<chunk or name>, "key"
    /// <text>, "field" <id>:<value>, "select" (behind an edit), "undo",
    /// "redo" and "save" <folder>.
    struct Step
    {
        std::string name;
        std::string value;
    };
    std::vector<Step> steps;
};

/// "select=<walk or name>", "language=french", "hidden=on|off",
/// "zoom=fit|<percent>" and "backdrop=<picture file>", comma separated, as the
/// --window switch spells them,
/// and the edits: "move=<x>:<y>", "size=<w>:<h>", "picture=<field>:<picture>",
/// "key=<text>", "field=<id>:<value>", "undo", "redo", "save=<folder>"; a
/// select behind an edit is a step of its own.
[[nodiscard]] ReadState<WindowState> readWindowSwitch(std::string_view settings);

/// What the transport of the sound or the video document does once its clip is
/// read. The --sound and --video switches fill what they name; a tab put aside
/// fills the position, the pause and the loop.
struct PlaybackState
{
    /// True plays, false stays paused.
    std::optional<bool> play;
    /// The Loop box of the sound document.
    std::optional<bool> loop;
    /// Percent; set at once, for both documents.
    std::optional<int> volume;
    std::optional<double> seekSeconds;
    /// Pictures the video steps once its seek is done.
    int steps = 0;
    /// "variant" or "all": the button of a sound action pressed once its events
    /// are listed.
    std::string plan;
};

/// "play", "pause", "stop", "loop=on|off", "volume=0..100", "seek=<seconds>",
/// "variant", "all", as the --sound switch spells them.
[[nodiscard]] ReadState<PlaybackState> readSoundSwitch(std::string_view settings);
/// "play", "pause", "stop", "volume=0..100", "seek=<seconds>", "step=N", as the
/// --video switch spells them.
[[nodiscard]] ReadState<PlaybackState> readVideoSwitch(std::string_view settings);

/// How the script or the XML document shows its text. The --script and --xml
/// switches fill what they name; a tab put aside fills the view, the search,
/// the scroll and the text typed into a script.
struct SourceState
{
    /// "source", "listing", "stored" of a script, "formatted", "stored" of a
    /// block; empty leaves the view as it is.
    std::string view;
    std::optional<std::string> find;
    /// A row of the Mentions list of a script, clicked.
    std::string mention;
    /// A line of the text of a script, from 1: the cursor goes to it and the
    /// view shows it (a call site of the Quests document, "line=24").
    std::optional<int> line;
    /// The values of the vertical and the horizontal scroll bar of the text.
    std::optional<int> scroll;
    std::optional<int> sideScroll;
    /// The text typed into the editor of a script and not applied; none when
    /// the script is not edited or holds what the editor started from.
    std::optional<std::string> draft;
    /// The --script switch: "start" edits the text the document starts from,
    /// "@<path>" the text of a file; `apply` then compiles it as Apply does.
    std::string edit;
    bool apply = false;
};

/// "<record>,view=source|listing|stored,find=<text>,mention=<name>,line=<n>,
/// edit=start|@<path>,apply=1", as the --script switch spells them; the
/// record (an entry without "=") names the script and is no part of the view.
[[nodiscard]] ReadState<SourceState> readScriptSwitch(std::string_view settings);

/// What *Apply* of the editor of a script does with its text: nothing when the
/// text is the one the editor started from (a step would mark the file edited
/// with bytes it already holds), a request of the session when anything differs,
/// a comment or a space as well.
enum class ScriptApply
{
    Nothing,
    Request,
};
[[nodiscard]] ScriptApply scriptApplyOf(std::string_view started, std::string_view text);
/// "view=formatted|stored,find=<text>", as the --xml switch spells them.
[[nodiscard]] ReadState<SourceState> readXmlSwitch(std::string_view settings);

/// What the model part does with the next model once it is open: --play names
/// a clip that plays, --part a part; a tab put aside names the clip, the time
/// and the part, paused.
struct ModelState
{
    /// The clip by name; empty leaves the rest pose.
    std::string clip;
    bool play = false;
    /// Microseconds into the clip.
    std::optional<u64> time;
    std::optional<int> part;
};

/// How a document of the viewport came to it: the wall time of the reading
/// of its file and of the building of its scene on the worker, milliseconds;
/// none for one the keeper of scenes gave back.
struct ReadTimes
{
    double readMs = 0.0;
    double buildMs = 0.0;
    bool kept = false;
};

/// A body, track and event of the cutscenes of a map, by their places in the
/// file; -1 where none is picked.
struct CutscenePick
{
    int body = -1;
    int track = -1;
    int event = -1;

    [[nodiscard]] bool operator==(const CutscenePick& other) const = default;
};

/// What a map shows besides its camera, which the window keeps beside it: the
/// selection, the group switches, the lighting variant, the state its structure
/// pieces are drawn in and the cutscene picked. The family and stand-in switches
/// belong to the user and stay as they are across maps.
struct MapState
{
    /// Entity ids, the current one among them.
    std::vector<u32> selection;
    u32 current = 0;
    /// One per group of the file, in its order.
    std::vector<bool> groups;
    int environment = 0;
    int structureState = 0;
    /// The scripts of the stage drawn over it, in their order, and the meta
    /// ints they were laid with.
    std::vector<std::string> stage;
    std::map<std::string, i32> ints;
    CutscenePick cutscene;
};

/// The state of a document while its tab is not in front and another document
/// took its viewer: one of the above, by the viewer of the document.
using DocumentState =
    std::variant<std::monostate, MapState, ModelState, TextureState, PlaybackState, SourceState, WindowState>;

} // namespace th::app
