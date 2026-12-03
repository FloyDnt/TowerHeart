#pragma once

#include <th/core/result.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace th::app {

/// The switches of one run of the window, as main() reads them off the
/// command line and the main window applies them. Free of Qt: the texts are
/// UTF-8, and a text left empty is a switch the run did not name.
///
/// TowerHeart.exe <project.thproj> skips the launcher; --open "<file>|<chunk>"
/// opens the document that fits that asset in a tab of its own as soon as the
/// catalog can resolve the key (given several times, a tab each in their order,
/// the last one in front and the others read when they come to the front; the
/// switches below that act on a document act on the last one), --tab N brings
/// the Nth tab of the strip to the front once the documents of the switches
/// have opened, and a chunk spelled "script:<name>" opens one Lua chunk of that
/// file instead (a record name on a map, a record chunk or name in a pack,
/// the field path of a campaign record of the system pack, or the number of
/// the chunk in the file; an .omp file also raises the map, so Mentions and
/// the Map panel have it to show against), a chunk spelled "xml" (or
/// "xml:<item>" for one of System.psp's extra text items) opens the editor
/// XML block of that pack instead, --xml "view=formatted|stored,find=<text>"
/// says how to show it, --play "<name>" starts one of its animations as soon
/// as it is open, --part N highlights one part of it (the Material section of
/// the inspector follows that highlight), --overlays "skeleton,bounds"
/// switches viewer overlays on beforehand, --texture "channel=a,face=3" says
/// how the picture is to be shown ("replace=@<file>" or "replace=<file>|<chunk>"
/// then offers a new picture to it, "confirm=1" without the question; the words of
/// a form, "size=picture,format=dxt5,levels=top,normal=turn", ask the record of
/// another shape, "add=<name>" a texture added beside the one open, six
/// "@<file>" joined by "|" the faces of a cube map), --material
/// "slot=<field|role>,texture=<chunk|pack|chunk>" points a slot of the material
/// the Inspector shows at a texture ("confirm=1" without the question), --window
/// "select=<walk or name>,language=french,hidden=on,zoom=fit" says how a window
/// of the interface is shown (the control selected, the language of its texts,
/// the controls its record does not mark visible drawn), --view "scene|front|side|top|selected,..."
/// moves the camera once the document of --open finishes loading, the words in
/// order: scene frames the scene as F does, front, side and top are the presets
/// of 1, 3 and 7 (on a map they turn the view about the point it looks at, so
/// "scene,top" is the whole map from above), selected frames the entity
/// --map-select names ("top,selected" frames it from above), --map-show
/// "no-helpers,no-spawners,no-cameras" moves the switches of the Map panel
/// once a map is open, families by their labels plus helpers, spawns,
/// cameras, links, calls, lights and zones, --map-env "<name part>" picks the
/// environment variant of the map by preset name, --map-structure-state <n>
/// draws its structure pieces in state n and --map-stage
/// "<script>[,<script>]" at the stage those scripts set, laid in that order
/// over the state (both from the first reading of the map --open names; a
/// script the map lacks is logged and the stage dropped), --map-select "<name|id>"
/// selects one entity of it, --outliner
/// "search=<text>,select=<id>,ctrl=<id>,hide=<group>,..." runs steps of the
/// Outliner panel on the open map in order (see OutlinerPanel::applySwitch),
/// --script "<record>[,view=source|listing|stored][,find=<text>]
/// [,mention=<name>][,line=<n>]" opens one script of the open map and says
/// how to show it (`line` tints a line of the text and scrolls to it), --lab
/// "<file>|<chunk>[,view=hex|tree|stats|find][,select=<field
/// path>][,find=f32:lo:hi|i32:N|bytes:<hex>|text:<string>][,offset=N]" opens
/// the Format Lab on those bytes (a switch of its own: it reads the pack
/// itself and needs no catalog, so a run naming --lab and --open both ends on
/// the document of --open), --document localization|quests opens a document
/// of the text of the game the way its View menu entry does and searches it
/// for the text behind a colon, --document "cutscene:<map>|<body>|<event>"
/// raises the Cutscenes panel of the open map and picks that scene (and,
/// behind a second bar, one event of it by label or as "#N"; --play
/// "<seconds>" beside it sets the clock of that scene and shows the frame,
/// paused), --quest "<quest>[,<step>]..." opens the Quests document on one
/// quest and runs the steps in order once the links of the quests are read:
/// `expand=<group>` opens a group (enabled, completed, counted, read or
/// completion), `open=<group>:<n>` activates its nth row as a double click
/// does (a site opens its script at the line of the call),
/// `set=<property>:<value>` edits a property through the session of the quest
/// file as its cell does, `rename=<name>` asks for the rename the document
/// refuses, `undo` and `redo` press the items of the Edit menu and
/// `save=<folder>` writes the mod folder,
/// --sound "play,loop=off,volume=40,seek=1.5" moves the transport of
/// the sound document ("variant" or "all" presses that button of a sound
/// action --open names, once its events are listed) and --video
/// "play,seek=20,volume=40,step=2" that of the video document,
/// --layout-preset "default|models|map|text" applies a Window > Layout preset
/// in place of the saved panel layout (the saved window geometry stays),
/// case-insensitively, before the switches above (an unknown name is logged
/// and the saved layout is restored), --console
/// "show,level=warning,category=app,find=layout" raises the Console dock
/// ("show") and sets its filter from the rest (see parseConsoleFilter; a bad
/// field is logged and the filter is left as it was), --settings
/// "show,grid=off,msaa=8,background=#404040,fly-speed=30,
/// fly-invert-horizontal=on,fly-invert-vertical=off,volume=40,
/// export-preset=Unity,export-layout=flat,export-overwrite=on,
/// log-level=debug" opens the Settings dialog ("show") and applies the rest
/// for this run alone, without writing the store (a bad field is logged and
/// nothing changes), --export "folder=<folder>[,preset=<name>]
/// [,layout=mirror|flat]" exports the asset --open names as soon as the
/// catalog can resolve it, with the settings' own export preset, layout and
/// overwrite unless the switch overrides the preset or the layout (needs
/// --open; without it the switch is only logged), --audit tooltips walks
/// every top level window once the switches above have run and logs every
/// QAction, button, combo box, line edit, slider and spin box that carries no
/// real tooltip, plus a final count, --audit perf times the run to the
/// catalog, to the open map and to its first frame, logs every stall of the
/// UI thread over 100 ms with its receiver, the peak memory and the kept
/// scenes with their bytes, and quits once the scene has settled, --audit tabs brings the tabs of the --open switches
/// to the front in turn, once and then ten rounds, logs the time of each from
/// the click to the whole frame and the memory of the process, and quits,
/// --audit kept plays the cases that keep or end the scene of a tab (two maps
/// and two models of the --open switches) through the handlers of the window,
/// logs one line a case and quits with 0 when none failed,
/// --audit drop=<template id> hands the window the
/// enter, a move and the drop of a drag of that template from the Assets
/// panel onto the middle of the viewport once the map is open, logs the
/// answers and the entity added, and quits with 0 when one was added and 1
/// when not (all of them stand in for the addressed keyboard and mouse input
/// the GUI automation rules keep off the owner's desktop); --edit
/// "<locator> <field> <value>" edits the file of the asset --open names once
/// it is open (repeatable, applied in order: "entity=<id> position 1,2,3" on
/// a map, "record=<chunk> 36 1.8" on a record of a pack, "walk=<path>
/// <value>", "copy entity=<id> position=<x,y,z>", "remove entity=<id>"),
/// --add "template=<global id> position=<x,y,z> [group=<name>]" adds an
/// entity from a template the same way (the --edit line "add ..."), --select
/// "<id>,<id>,..." selects those entities of the map (the first the current
/// one) and --box "x0,y0,x1,y1" the ones whose position a box of the viewport
/// holds (logical pixels), --drag "<id> dx,dz" drags that entity of the map by
/// dx, dz units over the ground, --nudge "<id> dx,dy,dz" moves it the way the
/// arrow keys do, --rotate "<id> x|y|z degrees" turns it by a ring of the
/// gizmo and --move-axis "<id> x|y|z units" moves it along an arrow, all
/// through the code of the mouse and the keys and with the whole selection
/// when the entity is in it (repeatable, in the order given, after the --edit
/// lines), --undo presses Edit > Undo once the edits have landed
/// (repeatable), --hover "<id> move-x|...|rotate-z|centre" then puts the
/// pointer over a handle of the gizmo of that entity and logs where each
/// handle is taken, and --save-mod "<folder>" then writes the edited files
/// into that folder the way File > Save as mod folder does; --edit
/// "text=<key> <language> <text>" sets a string of a table and needs no
/// --open (with --document text the Localization document shows the cell).
struct Switches
{
    /// The first argument when it names a .thproj file.
    std::string project;
    /// The --open switches in their order.
    std::vector<std::string> opens;
    std::string tab;
    std::string play;
    /// The text of --part, read as a number where it is applied; absent when
    /// the run names no part.
    std::optional<std::string> part;
    std::string overlays;
    std::string texture;
    std::string material;
    std::string view;
    std::string mapShow;
    std::string mapEnvironment;
    std::string mapStructureState;
    std::string mapStage;
    /// --map-ints "<name>=<n>[,...]" and --map-save-slot <slot>: the meta ints
    /// the stage of the map of --open is laid with, those of the slot first
    /// and the pairs over them (map::parseMetaInts, save::readSlotFile).
    std::string mapInts;
    std::string mapSaveSlot;
    /// --gizmo position|model: the gizmo at the position of every entity, or
    /// at the middle of a model its position lies far from (the default).
    std::string gizmo;
    /// --helper-boxes show|hide: the helper boxes of the models drawn, or left
    /// out of a model that draws anything else (the default).
    std::string helperBoxes;
    std::string sound;
    std::string video;
    std::string document;
    std::string quest;
    std::string window;
    std::string mapSelect;
    std::string outliner;
    std::string script;
    std::string xml;
    std::string lab;
    std::string layoutPreset;
    std::string console;
    std::string settings;
    std::string exportTo;
    std::string audit;
    /// The --edit lines in order; --add "<value>" is the line "add <value>".
    std::vector<std::string> edits;
    /// --select, --box, --drag, --nudge, --rotate and --move-axis in the order
    /// given: the name of the switch and its value.
    std::vector<std::pair<std::string, std::string>> moves;
    std::string hover;
    std::string saveMod;
    /// How many times --undo stands on the line.
    int undo = 0;
};

/// What a command line holds: the switches the table names, and a refusal
/// ("unknown switch: --frobnicate") for every argument that stands where a
/// switch would and starts with "--" but names none.
struct ParsedSwitches
{
    Switches switches;
    std::vector<Error> refused;
};

/// Reads the switches of a command line, `arguments[0]` being the program.
/// Every argument is looked at as a name, the value of a switch included: a
/// switch with a value takes the argument behind it (none when it stands
/// last), --undo is counted wherever it stands, a repeated switch keeps its
/// last value (--open, --edit, --add and the switches of `moves` add up). An unknown
/// name is refused and the arguments after it are read on: the one behind it
/// is no value of it, but read as a name in its turn.
[[nodiscard]] ParsedSwitches parseSwitches(const std::vector<std::string>& arguments);

} // namespace th::app
