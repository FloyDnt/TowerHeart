# TowerHeart

Asset studio for *Overlord* (2007). Point it at an installation of the game and it indexes every
resource pack, map and media file, shows the content in an editor-style window (OpenGL viewport,
asset browser, inspector, console, and a Format Lab document over the raw bytes) and exports it to open formats — models with skeletons and
animations, textures, maps with all placed objects, sounds, videos, scripts, text.

It comes as two programs: `TowerHeart.exe`, the window, and `thcli.exe`, the same readers and exporters
on the command line.

![A model of the game in the viewport, its animations in the timeline](media/viewport-model.png)

## Getting started

1. **Install.** Unpack the archive (`TowerHeart-<version>-win64.zip`) anywhere you like; there is no
   installer. The window keeps its log and the list of recent projects under `%APPDATA%\TowerHeart`
   and its settings in the registry key of the user (`HKCU\Software\TowerHeart`); the program folder
   stays as it was unpacked. It needs Windows 10 version 1903 or later and a graphics driver
   with OpenGL 4.5. The game has to be installed too: the tool reads its files and ships none of them.
2. **Open a project.** Start `TowerHeart.exe`. In the launcher pick *New project...*, name it, point
   *Game folder* at the installation (the folder that holds `Resources` and `Maps`) and *Project
   folder* at a folder of your own; the project file and its cache are written into a new folder of
   the project's name inside it. Next time the project is in the *Recent projects* list. The window
   opens at once and indexes the installation in the background; a project that has been opened
   before reads the catalog from its cache instead.
3. **Find an asset.** The *Content* tree on the left filters by kind or resource pack, and a map node
   leaves that map file alone; the *Assets* table lists what is left, and the search field matches
   names and chunk keys (`beetle`, `[FIRE_BEETLE]OBJ`). The *All / Base game / Expansion* box narrows
   the table to one half of the installation. A single click selects a row and fills the *Inspector*;
   a double click opens it in the preview tab over the centre, and a sound plays at once (step 11).
4. **Look at it.**
   - A **model** opens in the viewport: drag with the left button to orbit, with the right or middle
     button to pan, wheel to zoom, `F` to frame, `1` `3` `7` for the front, side and top view, `F5` for
     the fly camera. The *Timeline* lists the animations that fit its skeleton; the *Inspector* lists
     its parts and materials. *View* switches the skeleton, bounds, wireframe and shading modes, and
     the fog of a map, which a model without one does not show.
   - A **texture** opens in a picture view with its mip levels, faces and colour channels.
     ![A texture with its mips and channels](media/texture-viewer.png)
   - A **map** loads its landscape and every placed object under the sky of its lighting preset. The
     *Map* panel switches families of objects, editor helpers, spawn groups, cutscene cameras, links,
     script calls, point lights and environment zones on and off, picks the lighting preset and the
     object groups, and sets the groups the way one of the map states of the file does. Its *Structure
     states* list draws every structure piece whose template lists states (the rooms of the Tower among
     them) in the state picked, 0 when a map opens. It offers state 0 and every state in which a piece
     links a model other than the one it shows in state 0, each number with the count of the pieces that
     have a model in it, and is left out on a map where that leaves state 0 alone; a piece without a
     model in the state picked
     is left out of the view while the *Outliner* still selects it. Its *Stage* list draws the map at a
     stage of the story: the scripts of the map that set the states of its pieces by numbers their byte
     code holds (no script is run), listed by name, each with a check and the count of the pieces it
     sets. The checked ones give their pieces their states over the *Structure states* number, laid the
     one that sets more pieces first (by name between two that set as many), so a base stage
     (`_S03_Fixed` on the Tower) comes before what is laid over it (a mistress level, the upgrades), and
     picking a map state checks the script of its name with a leading `_` where the map has one. A
     destructible prop whose template lists states keeps the model of its template until a script of the
     stage sets its state (the cage of the jewel at `_S04_Jewel`). Under the list, *Meta ints* takes the
     numbers the scripts read by `GetMetaInt` (`Buy_Throne=3, Buy_Spikes=5`), typed or read from a save
     slot of a profile with *Slot...*: a script that sets a piece to several numbers without them (the
     bought blocks of the Tower) is laid with the tests they decide. Click an object
     to see its fields, the scripts that name it and the calls they make; a zone also shows the preset
     it blends to and its two radii. On a map `F` frames the whole map and `Shift+F` the selection,
     while `1` `3` `7` turn the view to the front, side and top of the point it looks at (the
     selection, else what lies in the middle of the view) and keep the distance to it.
     ![A map with the Map panel, its environment zones and map states, and a zone in the Inspector](media/map-panel.png)
   - The **Cutscenes** panel, next to *Map*, lists every cutscene of the open map with its events; a
     click on a row shows, in the *Inspector*, the camera, the line of dialogue as text, the voice
     file and the Lua the event runs; a double click on a script event opens its script.
     ![The cutscenes of a map](media/cutscenes-panel.png)
   - A **script** opens as source decompiled from the byte code, as a listing or as stored; the
     panel on the right lists the objects that mention it. Every chunk of a map opens so: a record of
     item 25, a script of the map itself, a script event of a cutscene, and the condition of a line of
     a spawner, which shows its source and says that the file keeps no byte code for it.
     ![A script of a map](media/script-viewer.png)
5. **Export.** Select assets in the table and pick *Export selected...* from the context menu (or
   *File → Export...* for the open one). Choose a folder and a preset; the run shows up in the
   *Jobs* panel with a cancel button. A model goes out as glTF 2.0 with its skeleton, clips and PNG
   textures, a picture as PNG, TGA or DDS, a map as a glTF scene with a CSV of its entities. The
   folder gets a `report.json` that says what was written. *File → Export text...* writes every
   string table and the quests. The same runs are available as `thcli export`, see below.
6. **Read a sound.** A sound opens as a waveform with play, loop and volume controls; the table beside
   it gives its codec, rate, channels and length. An export writes a 16 bit PCM `.wav`.
   ![A sound with its waveform and fields](media/sound-viewer.png)
7. **Edit a field.** In the *Inspector*, the *Structure* rows of a record and the *Fields* of a map
   entity whose type the schema knows (a number, a vector, a rotation, a string, a colour) take a new
   value on a double click or `F2`; an edited row is tinted, a map shows the change once it is read
   again, and the title carries `*` while edits are unsaved. *Edit → Undo* (`Ctrl+Z`) and *Redo*
   (`Ctrl+Y`) name the edit they take back. *File → Save as mod folder...* writes every edited file
   into a folder of your choice in the layout of the game, each with a `.recipe.json` of its edits
   that `thcli mod apply` replays on another installation; a folder inside the game is refused, and
   the files are carried into the game by hand.
8. **Edit a map with the mouse.** Click an object of a map to select it, then drag it with the left
   button: it follows the ground under the pointer (an object standing on a floor above the terrain
   keeps its height), `Shift` changes the height alone and `Ctrl` moves it by whole units; `Esc`
   puts it back. The arrow keys move it by one unit (`Shift`: a tenth) along the axis nearest the
   view, `PgUp` and `PgDown` raise and lower it. `Ctrl+D` copies it one unit along x and selects the
   copy, `Del` takes it out; a right click offers *Copy here*, *Delete...* and *Move to...*. Before
   a removal the window lists the scripts, chunks and entities of the map that name the object and
   still will; for a structure piece it adds that the spot may have no floor left in the game (the
   ground there is the pieces themselves). Every drag, key press, copy and removal is one step of *Edit → Undo*
   ("position of PQ_BLOCKER_01"), and the scene follows it without reading the map again.
   *View → Frame selected entity* (`Shift+F`) brings the camera to the selection.
   The selected object carries a gizmo (*View → Gizmo*, on by default): the red, green and blue arrows
   move it along the world x, y and z axis (`Ctrl`: whole units), the rings of the same colours turn it
   about that axis (`Ctrl`: steps of 15 degrees, `Shift`: 90), and the square in the middle drags it over
   the ground as above; `Esc` puts it back
   and each release is one step of *Edit → Undo* ("rotation of PQ_BLOCKER_01"). An object whose position
   lies more than ten units outside the box of what it draws (the pieces of the Tower, which keep one
   origin for the building) carries the gizmo at the middle of that box: an arrow moves it by the travel
   of the gizmo, a ring turns it about that middle and writes the turn and the position as one step;
   *View → Gizmo at the Position* (`--gizmo position`) keeps the gizmo at the position of every object.
   The helper boxes some models carry (a unit cube about the origin of a model or a bone that names
   collision, a pivot or a dummy) are left out of a model that draws anything else, in the map and in the
   model viewer, neither drawn nor picked; *View → Helper Boxes* (`--helper-boxes show`) draws them. So is the stand-in
   of the Tower, "Dummy Model [DO NOT REMOVE]" (`[OVERLORDTOWER_STATIC_OPTIMIZED]OBJ\0`), the model its invisible walk
   planes and vision block name and the one many of its pieces fall back to in a state: it draws nothing, a selection
   still holds the piece, and the switch draws it. So are the four models of helper boxes alone the maps place (a walk plane
   and the hit volume of the armory on the Tower, a walk plane on Tower_Dungeon, the floor of the arena of the Spawning Pit). The inspector takes the
   rotation as yaw, pitch and roll in degrees (a double click on *Rotation* or *Angles*) and the seed of
   the object (*Seed*, 0 to 255); the scale an object has is not stored in the map, and *Scale* shows the
   one the template's range and the seed are thought to give. An object whose record stores no rotation
   gets the field from the first turn of a ring or the first angles typed, put into the record where the
   game stores it. A structure piece is the exception: the game turns it by its quarter turns about y
   (field 61), about its position, the corner of its block, so it carries the ring about y alone, turns in
   steps of 90 degrees, and a turn is written as field 61 (and as field 21 too where the piece carries one);
   *Quarter turns* in the inspector shows and takes the field.

   Several objects are selected at once: `Ctrl`+click adds an object to the selection or takes it out,
   `Shift`+click adds it, a drag of the left button over empty ground (in the Fly camera of a map) draws
   a box and selects every object whose position it holds (`Ctrl` adds them to the selection), a click on
   the ground or `Esc` clears it. Every selected object carries a frame, the current one, which the
   inspector shows ("and 2 more" beneath) and the gizmo stands on, a brighter one; the *Map* panel and
   the status bar say "3 entities selected". A drag of any selected object, the arrow keys and an arrow
   of the gizmo move them all by the same amount, each object on the terrain kept on the ground and any
   other at its height; a ring turns them all about the current one, their positions carried round it
   and their own turns turned with it (a selection that holds a structure piece turns by quarter turns
   about y alone); `Ctrl+D` copies them all, the copies becoming the selection; `Del` removes them after
   one dialog that lists what refers to each; *Move to...* moves the current one to the position typed
   and the others by the same amount. Each of these is one step of *Edit → Undo* ("move of 3 entities",
   "turn of 3 entities", "copy of 3 entities", "removal of 3 entities"). A structure piece turns about
   its position, the corner of its block, as the game turns it; with `Alt` held a ring turns it in place,
   about the centre of its model, its position carried round that centre. The inspector's *Pivot* row
   says how far the position of an object lies from the centre of its model.
9. **Place a new object.** Drag a row of the kind *template* out of the Assets table onto the map: the
   object stands where the pointer meets the ground (the terrain, or the floor of the selected object on
   an interior map), in the group of the selected object or `BASE`, and is selected. *Edit → Add entity...*
   (`Ctrl+Shift+A`) does the same by name: a search over the templates of the installation, the group and
   the position, which starts at the centre of the view on the ground. The record is built from what the
   game's own maps store for the class of the template (`thcli lab add` below); a spawner, a logic entity,
   a point light and a few rare classes are refused with the reason in a toast. The step is one *Edit →
   Undo* ("Forge Torch added"), and the scene shows the object at once when the map already draws one of
   that template, else it is read again.
10. **Find an object in the Outliner.** The *Outliner* panel, under *Content*, lists the open map as a tree:
    the object groups in the order of the file, each with its objects (the script name, or the template name
    when there is none, the template beside it, the id in the tool tip), then the spawn groups with their
    units, the cutscene cameras, the cutscenes and rails, the cutscene bodies, the point lights and the
    environment zones. A click on a row selects the object as a click in the viewport does (`Ctrl` toggles,
    `Shift` adds), a group row selects its objects, a double click frames the object, and a right click
    offers *Frame*, *Copy beside*, *Move to...*, *Delete...*, *Hide*, *Hide others* and *Show all*; what is
    selected in the viewport is selected in the tree and its group opened. The check box of a group is the
    switch of the *Map* panel (one setting, shown in both), the check box of an object hides that one from
    the viewport for as long as the window is open; neither is an edit of the map, and a click on a box
    hides or shows without selecting. What is hidden is never selected: hiding a selected object takes it
    out of the selection, and a group row selects only the objects shown. The search field narrows
    the tree to the names, templates and ids that hold the text, *Families* to the families of the *Map*
    panel, *Selected only* to the selection. A copy, a new object and a removal change the rows in place.
11. **Keep several documents open.** Every document opens in a tab of the strip over the centre. What is
    opened by browsing (a double click in *Content*, *Assets* or *Dialogue*, a link of the *Inspector*)
    takes the preview tab, whose title is in italics, and replaces what it showed, so listening through
    thirty sounds leaves one tab. A tab is kept when its title is double-clicked, by *Keep open* of its
    menu, when its file holds unsaved edits, and when it was opened as one: *Open in new tab* in the menu
    of a row, `Ctrl` with the double click, the *View* menu, *Open in Format Lab*, `--open`. Localization,
    Quests, System Tables and the Format Lab have one tab each. A tab that comes back to the front shows
    its document as it was left: a map its camera, selection, group switches, lighting, structure state,
    stage and cutscene, a model its camera, part, clip and time, a picture its level, face, channel, zoom and
    scroll, a sound or a video its place, paused, a script or an XML block its view, search and scroll.
    One viewer of each kind stands behind the tabs. A map or a model whose tab goes out of sight keeps
    its scene, in memory and on the video card, so its tab comes back at once; a model stands still
    until then. The scenes kept are held within a budget of the project (*Project Settings*: *Kept
    scenes, video card* 1024 MB and *Kept scenes, memory* 2048 MB by default, 0 keeps none), the one
    out of sight longest going first; a scene whose file or a pack it drew pictures from was edited
    since is not kept. Any other tab whose document another one of its kind took in between reads it
    again (an edited map from its session), the viewport saying *Reading <name>...* meanwhile; one whose
    document is still in its viewer comes back at once. One sound plays at a time: it goes on under another tab until another
    sound opens or its tab is closed. The cross of a tab, the middle button, `Ctrl+W` and *Close*,
    *Close others*, *Close all* of the menu of a tab close it, after which the tab used before it comes
    back; `Ctrl+Tab` and `Ctrl+Shift+Tab` walk the strip, a tab can be dragged along it. Closing never
    asks: the edits of a file stay in its session, its tab is marked `*` while they are unsaved, and
    *Undo* or *Redo* of an edit of another file brings the tab of that file to the front.

Anything the tool has no viewer for opens in the Format Lab: *Open in Format Lab* in the context
menu of the table shows the bytes of the record, its structure tree, the names of the fields that
are known and a survey of the whole class. See *Running* below for how to open it from the command
line.

![The Format Lab on a model record](media/format-lab.png)

## Layout

```
src/core        foundation: binary reader/writer, results, log, files, jobs, json
src/container   the list/record container shared by every game file; packs; structure tree
src/formats     geometry · image · map · audio · video · script · text
src/render      OpenGL 4.5 renderer (no Qt)
src/export      exporters (glTF, images, media, tables)
src/project     project files and the asset catalog
src/lab         format research bench: field schema, class statistics, hex with field marks,
                record diff, value search, and the Qt-free half of the Format Lab window
src/app         Qt 6 application (launcher, main window, panels, viewport)
src/cli         thcli — the command line tool, one command per reader (see Command line)
tests           Catch2 unit tests and tests over a real installation
scripts         environment setup (setup_env.ps1, install_qt.py)
```

## Build

Requirements: CMake 4.1+ (for the Visual Studio 2026 generator), Visual Studio 2026 with the
*Desktop development with C++* workload, and for the application Qt 6.12 plus vcpkg.
`scripts/setup_env.ps1` installs all of it (Visual Studio and CMake through winget, Qt through
`scripts/install_qt.py` — no Qt account needed — and vcpkg into `D:\vcpkg`); it sets `TH_QT_DIR`
and `VCPKG_ROOT` for the current user.

```powershell
cmake --preset vs2026-vcpkg          # everything: Qt application, renderer, CLI, tests
cmake --build --preset vs2026-vcpkg-release
ctest --preset vs2026-vcpkg-release  # set TH_GAME_ROOT=<game folder> for the tests over a real installation

cmake --preset vs2026                # core libraries and thcli only, no third-party packages
```

Older presets (`vs2022*`, `vs2019*`) exist for machines without Visual Studio 2026. Output:
`build/<preset>/bin/<Config>/TowerHeart.exe` (Qt deployed next to it), `thcli.exe`, `th_tests.exe`.

### Archive

`scripts/package.ps1` builds the distribution archive from a built tree (`-BuildDir build/vs2026-vcpkg` by
default, `-OutDir dist`): `dist/TowerHeart-<git describe>-win64.zip` with `TowerHeart.exe` and `thcli.exe`, the
Qt runtime put in place by `windeployqt`, the Microsoft C++ runtime, `LICENSE`, `THIRD_PARTY.md`, this file and
a `licenses/` folder. The install rules are in `cmake/TowerHeartPackage.cmake`; `cmake --install` gives the
same folder. After packing, the script unpacks the archive and starts `thcli.exe --help` and `TowerHeart.exe`
with an empty `PATH` (`-SkipApp` leaves the window out, `-NoSmoke` the whole test). The archive needs
Windows 10 version 1903 or later; the `package` job of the CI workflow builds one and keeps it as an
artifact.

### CI

`.github/workflows/ci.yml` runs once per change: on a pull request to `main` and on the push of a merge into
`main`; a push of a branch alone starts nothing, and a new push to a pull request cancels the run it
supersedes. `format` checks the tree with clang-format and `build` builds with warnings as errors and runs
`th_tests`; `package` builds the archive on `main` only, or when the workflow is started by hand.

## Running

`TowerHeart.exe` opens the launcher: pick a recent project, create one from a game installation
folder (the one with `Resources/` and `Maps/`) or open a `.thproj` file.
`TowerHeart.exe <project.thproj>` skips the launcher.

`--open "<file>|<chunk>"` opens that asset in a tab of its own; given several times it opens a tab for
each in their order, the last one in front (the others are read when they come to the front), and the
switches that act on a document act on the last one. `--tab N` brings the Nth tab of the strip to the
front once the documents of the switches have opened and their edits have landed:

```powershell
TowerHeart.exe <project.thproj> --open "Maps/Tower/Tower.omp" --open "Maps/domain_01/Main Domain/HalflingMain.omp" --tab 1
```

The Format Lab document opens from the context menu of the asset browser or the content tree, from
*View → Format Lab*, or from a switch of its own:

```powershell
TowerHeart.exe <project.thproj> --lab "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\10,select=34"
TowerHeart.exe <project.thproj> --lab "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp,find=f32:16:16,view=find"
```

The asset key comes first; the fields behind it are `view=hex|tree|stats|find`, `select=<field path>`,
`find=f32:lo[:hi]|i32:N|bytes:<hex digits>|text:<string>` and `offset=N`. A key with no chunk opens the
whole file: the top list of a pack, the main list of a map.

A map opens the same way, and the switches of the *Map* panel can be set before it shows:

```powershell
TowerHeart.exe <project.thproj> --open "Maps/domain_01/Main Domain/HalflingMain.omp" --layout-preset map --map-show "zones,no-helpers"
```

`--map-show` takes the labels of the families and `helpers`, `spawns`, `cameras`, `links`, `calls`, `lights`
and `zones`, each with `no-` in front to switch it off; `--map-env "<part of a preset name>"` picks the
lighting preset, `--map-structure-state <n>` draws the structure pieces in state n and `--map-stage
"<script>[,<script>]"` at the stage those scripts set, with the meta ints of `--map-save-slot <slot>` and
`--map-ints "<name>=<n>[,...]"` over them, and `--map-select "<name|id>"` selects one object; `--view top,selected` frames it from
above, and `--view scene,top` shows the whole map from above (`scene` frames it as `F` does).
`--select "<id>,<id>,..."` selects several objects (the first the current one) and `--box
"x0,y0,x1,y1"` the ones whose position a box of the viewport holds (logical pixels), the way the mouse
does; a `--drag`, `--nudge`, `--rotate` or `--move-axis` of an object of the selection then takes the whole
selection. `--outliner` runs steps of the Outliner in order: `search=<text>`, `select=<id>`, `ctrl=<id>`,
`shift=<id>`, `group=<name>`, `frame=<id>` (or `frame` alone for the current object), `expand=<group>`,
`hide=<group>`, `show=<group>`, `hide-entity=<id>`, `show-entity=<id>`, `hide-others`, `show-all` and
`selected-only=on|off`:

```powershell
TowerHeart.exe <project.thproj> --open "Maps/Tower/Tower.omp" --layout-preset map --outliner "select=33554861,ctrl=33554862,ctrl=33554863,frame"
```

The edits can be made from the command line as well, once the asset of `--open` is open: `--edit
"<locator> <field> <value>"` (the lines of `thcli mod recipe --set`), `--add "template=<global id>
position=<x,y,z> [group=<name>]"` (a new entity from a template, the add line of a recipe), `--drag "<id>
dx,dz"` (a drag of the entity over the ground, through the code of the mouse), `--nudge "<id> dx,dy,dz"` (a
move of the arrow keys), `--rotate "<id> x|y|z degrees"` (a turn by a ring of the gizmo), `--move-axis "<id>
x|y|z units"` (a move along an arrow), `--undo`, `--hover "<id> move-x|...|rotate-z|centre"` (the pointer
over a handle of the gizmo; the log names where each handle is) and `--save-mod "<folder>"`, each repeatable
and run in that order (the drags, nudges, turns and moves in the order given):

```powershell
TowerHeart.exe <project.thproj> --open "Maps/Tower/Tower.omp" --map-select 33554756 --drag "33554756 2,0" --undo
TowerHeart.exe <project.thproj> --open "Maps/Tower/Tower.omp" --rotate "33554756 y 90" --move-axis "33554756 x 2"
```

The text of the game is edited in the *Localization* document (*View → Localization*, or `--document text`): every string
table of the installation with the file it lives in on the left, its rows on the right with one column per
language. A double click or F2 on a cell of a language column opens it (Esc leaves it, an empty text is a
value), and Enter hands the string to the edit session of the file of the table, a pack or a
`Language/*.8ld` file, as one step of *Edit > Undo* ("text SYSTEM_RPK@MAINMENU@NEW_GAME english"). The cell
is rewritten in the XML of the table with every other byte kept, the size of the block follows, and a
`.8ld` is enciphered again; *File > Save as mod folder* writes the edited files with their recipes. A line
break of a cell shows as `\n`. `--edit "text=<key> <language> <text>"` needs no `--open`:

```powershell
TowerHeart.exe <project.thproj> --document text --edit "text=SYSTEM_RPK@MAINMENU@NEW_GAME english New Game (TowerHeart)" --save-mod "$env:TEMP\mod"
```

The picture of a texture is replaced in its document: *Replace from a file...* takes a PNG, TGA or DDS file,
and a texture row of the Assets panel dropped on the picture takes that texture of the game. A question says
what will be written first and what the record keeps: it keeps its size, format and levels unless asked, and
offers the size of the picture, another format, the whole chain or the top level alone where the game holds
such a texture for its use (the materials, the terrain set and the windows of the pack say the use); a picture
that looks like a normal map of the blue kind going into a texture read as a normal map is named, with a switch
that turns it into the layout of the game (x in the alpha, y in the green). A cube map takes a DDS cube map or
six pictures whose names end `_posx`, `_negx`, `_posy`, `_negy`, `_posz` and `_negz`, as the export writes them;
an interface picture takes a picture, and the window document shows it from the session at once. *Add a
texture...* adds a copy of the open texture under a name of its own, given a picture, and opens it. The step
goes to the edit session of the pack (*Edit > Undo* "picture of Green_Beetle_Color copy.DDS"); the document, the
slot thumbnails of the Inspector and every model or map read after it show the new picture, and *File > Save
as mod folder* writes the pack with its recipe and the picture file. *Set a slot...* under the material in the
Inspector points a slot at a texture of its pack or of a system pack, and the models drawn after the step show
it. `--texture "replace=@<file>"` or `"replace=<file>|<chunk>"` offers a picture once the texture of `--open`
shows (`size=picture`, `format=dxt5`, `levels=top`, `normal=turn` ask a form, `add=<name>` a texture added, six
`@<file>` joined by `|` the faces of a cube map, `confirm=1` makes the step without the question), `--material
"slot=<field|role>,texture=<chunk|pack|chunk>"` asks a slot of the material `--open` names, and `--edit
"texture=<chunk> @<file>"` is the line of a recipe:

```powershell
TowerHeart.exe <project.thproj> --open "Resources/Character Beetle.prp|[FIRE_BEETLE]TX\9" --texture "replace=@brick.png"
TowerHeart.exe <project.thproj> --open "Resources/Character Beetle.prp|[FIRE_BEETLE]TX\9" --edit "texture=[FIRE_BEETLE]TX\9 @brick.png" --save-mod "$env:TEMP\mod"
TowerHeart.exe <project.thproj> --open "Resources/Character Beetle.prp|[FIRE_BEETLE]TX\0" --texture "replace=@brick.png,add=Brick,size=picture"
TowerHeart.exe <project.thproj> --open "Resources/Character Beetle.prp|[FIRE_BEETLE]MAT\0" --material "slot=colour,texture=[FIRE_BEETLE]TX\2"
```

The data tables of `System.psp` are edited in the *System tables* document (*View → System Tables*, *Open
System tables* on `System.psp` in the Content panel, the button of the Format Lab on the whole pack, or
`--document tables[:<item or name>]`): the items 60 to 91 on the left with the lists of records inside them,
the chosen one on the right. An item is a property grid, one row per field with the name, type, value and
confidence the schema gives it (a field it does not name by the type its bytes suggest); a list of records
(the buyables of the tower, the corruption titles, the dungeon enemy types, the target priority sets, the sub
maps of the domains, the debug commands) is a grid with a row per record and a column per field. A cell of a
value opens on a double click or F2 and Enter sends one walk request through the edit session of
`System.psp`; a record is named by its id, `walk=70/92/#7/44` the cost of the buyable with id 7, so the
request finds it wherever an edit in front of it moved it ("cost of Banner 07 V 03" in *Edit → Undo*):

```powershell
TowerHeart.exe <project.thproj> --document tables:buyables --open "Resources/System.psp" --edit "walk=70/92/#7/44 1234" --save-mod "$env:TEMP\mod"
```

The quests of the campaign are shown in the *Quests* document (*View → Quests*, `--document quests[:<search>]`
or `--quest "<quest>"`) as a tree: the five domains, the sub maps of a domain, the quests, and the quests
without a domain under a node of their own. Under a quest stand its three text keys with their strings in the
language picked, its properties, and what ties it: the call sites of the nine quest functions that enable,
complete, count and read it, and every call of its own OnCompleted chunk. The sites are read off the byte code
of every chunk of the installation in a job when the document opens, and the status line says how long that
took. A double click on a site opens its script with the line of the call tinted, every chunk of a map by the
walk to its block as `thcli script` lists it; a site in the condition of a line of a spawner, Lua the map keeps
as source alone, opens that condition the same way, and the row *the spawner* under it opens the map with that
spawner selected and framed; a double click on a row that names another quest goes to that quest. A site says that a chunk makes the call, never under which condition. The
search shows the quests whose name, key or string holds the text with the domains above them open, and the
rows opened and shut by hand are kept across searches: a cleared search gives the tree as it was.

The plain properties of a quest are edited in place: a double click or F2 on the value of *Description*,
*Done*, *Done evil* (the keys), *Domain* and *Subdomain* (picked from the domains of `System.psp`, or none),
*CounterMax*, *ShowCorruption*, *Redemption* and *Field 51*. Enter sends one walk request through the edit
session of `Resources/System_Quests.spf` (`walk=1/#27/50`, CounterMax of the quest with id 27), so *Edit →
Undo*, *Redo* and *File → Save as mod folder* take it as any step; a property the record does not carry is put
in where the file keeps it and an empty key, domain or sub map leaves the zero byte the file writes for a
property that is not set. A sub map past the last of its domain is refused, and so is a domain that has no sub
map at the place the quest names. The name of a quest is not edited: the scripts call a quest by its name, so a
rename is refused with the count of the call sites that name it. The copy of the quest file inside `System.psp` (item
70/99) is not written by these edits.

```powershell
TowerHeart.exe <project.thproj> --quest "D1_FOOD,expand=completed,open=completed:1"     # a site, then its script at the line
TowerHeart.exe <project.thproj> --quest "D1_SERVANTS,set=CounterMax:12,undo,redo,save=$env:TEMP\mod"
```

A window of the game's interface (an asset of the kind *layout*, from `Interface.prp` or `Interface Patch.prp`)
opens in a document of its own: the 1920 x 1080 design space scaled to fit (the wheel zooms, a drag pans) on a grey
ground, its controls placed as the game places them, by their alignment fields (the percent of the edge each mode
keeps plus its offset, or centred), whatever their pixel fields say, and drawn in file order with what the game
draws of them: of a panel, a button, a list, a memo and an edit the frame of field 50 (from its eight pieces, the
corners at their size and the edges stretched) and the ground of field 51 inside it, each where its reference
carries the chunk beside the name, and nothing of a reference that names a picture alone nor of fields 54 and 55;
the picture of an image stretched over it; their texts in the language picked and in the fonts of the game, at the
left, the middle or the right as field 53 of a label and 63 of a button say, an icon `<I=n>` of a text as a small
numbered mark, a 3D model or an effect as a labelled box about its middle. *Backdrop...* lays a picture file behind
the window over the design space, a frame of the game to compare it with. *Hidden controls* draws, faded, the
controls whose record does not mark them visible and those field 154 keeps to the console. A click selects the
topmost control under the pointer; the tree of the controls beside the canvas follows and leads, and the fields of
the control selected are listed by their schema names, fact or hypothesis, with what each reference resolves to,
whether the game draws each picture, where the game places it when a pixel field is not what it uses, and its walk.

The document edits the copy of a window the game reads (that of `Interface Patch.prp` where the patch carries the
window again; the other copy is shown and takes no edit). A drag of the selected control moves it, a drag of one of
its eight handles sizes it, a number typed in the field list (a double click on its value) sets that field (a left,
top, width or height moves or sizes the control), a picture of the interface picked in *Pictures* goes into the
picture field chosen and no other (into field 50 or 51 with its chunk, so the game draws it; *Take off* leaves the
field at the zero byte the game writes where a control has none), and a key of the string tables picked or
typed in *Text keys* becomes the text of a label or a button (a text that is no key is written as a literal). A
place is written as the game reads it: the percent of the edge the alignment mode keeps, the offsets as they are,
so that the control lands on the pixel asked for at 1920 x 1080, the pixel fields following. Each edit is one step
of the edit session of the pack: *Edit > Undo*, *Redo* and *Save as mod folder* as for any edit, the tab marked `*`
while its pack holds a step; the window is read again from the session after every step.

```powershell
TowerHeart.exe <project.thproj> --open "Resources/Interface Patch.prp|[29081]0\19" --window "select=AudioBtn,language=french,hidden=on,backdrop=D:\Shots\options.jpg"
TowerHeart.exe <project.thproj> --open "Resources/Interface Patch.prp|[29081]0\19" --window "select=OptionsPnl,move=40:0,select=Options,key=SYSTEM_RPK@MAINMENU@EXTRAS,select=Column,picture=51:Text_Red35%.TIF,select=AudioBtn,picture=54:,field=63:2,undo,redo,save=$env:TEMP\mod"
```

## Command line

`thcli <command> ...` reads files and prints what it finds; nothing it does writes to the game folder.
The examples below use `$game` for the installation folder and `$pack` for one resource pack:

```powershell
$game = "D:\Games\Overlord"
$pack = "$game\Resources\Character Beetle.prp"
$map  = "$game\Maps\domain_01\Sub 01 - Slave Camp\SlaveCamp.omp"
$domain = "$game\Maps\domain_01\Main Domain\HalflingMain.omp"
$tower = "$game\Maps\Tower\Tower.omp"
```

The index of the templates of every pack, which `map --root`, `map --stage`, `lab` and an export of a map
need and a cold pass builds from every pack, is kept between runs in the temporary folder of the user:
`th_cli\templates.bin` for the commands, `th_export\templates.bin` for an export (about 1 MB each, checked
against the size and the time of every pack and built again when one changed). The temporary folder is the
one `TMP` names, so `$env:TMP = "D:\Cache"` in front of a run puts them there; deleting them costs one cold
pass. `--cache <dir>` of `catalog`, `export` and `lab stats` keeps the catalog of the installation in a
folder of its own.

A record of a pack is named by its chunk key, `[NAMESPACE]KIND\index`, shown in the *Chunk* column of
the asset browser and printed by `catalog`. `thcli help` lists every form of every command (see below);
the output here is cut to its first lines.

### Help, the manifest and the exit codes

`thcli help` prints every form of every command, the usage on the left and what it does on the right.
`thcli help <command>` (`thcli help lab set` for a subcommand of `lab` or `mod`), or `thcli <command> ...
--help`, prints that command alone, then the arguments and options of each form one per line: the kind of
the value, whether it is required, and what the command writes.

Each command is described once, as data, and the help, the parser and the manifest are made from that
description. An option a command does not take is refused, as is an argument more than its forms take and
a value that should be a number and is not one:

```
error: info takes no option --depth; thcli help info lists what it takes
usage: thcli info <file> [--json]
```

A line runs when it fits a form of its command: the count of its arguments lies between the required ones
and all of them, it gives no option the form does not list (the common options aside), every option the form
requires, and exactly one option of each group of the form (`--value` or `--value-file`). A line that fits no
form is refused with the reason of the form nearest it: what that form needs and the line does not give, what
the line gives and that form does not take. The nearest form is the one that leaves the fewest of the line's
arguments and options untaken, then the one that misses the fewest of what it needs; forms that tie are all
named, and a command of several forms names the form:

```
error: lab copy needs --entity (form lab.copy.entity)
usage: thcli lab copy <root> <map.omp> --entity <id|name> [--position <x,y,z>] [--id <id>] [--keep-name] --out <copy>
       thcli lab copy <root> <file>|<chunk> [--chunk <chunk>] [--id <id>] --out <copy>
```

The two forms of `text` both take one path, a game root or a file of one; a line fits both, and the command
tells them apart by what the path is.

A token that starts with two dashes is never the value of the option in front of it: `--root --json` and
`--depth --children 3` give `--root` and `--depth` no value and are refused with exit 2 and the usage. A value
that starts with two dashes goes with `=` (`--value=--json`); one that starts with one dash stands as it is
(`--value -1`, `--i32 -5`).

Every command ends with one of three exit codes:

| code | meaning |
|---|---|
| 0 | the command did what it was asked |
| 1 | the command ran and failed: a file it could not read or write, a name it could not find, data it refused, an asset an export could not write; or the tool found a fault in itself (`error: internal`) |
| 2 | a wrong call, refused before the command writes anything: an unknown command, subcommand or option, an option the command does not take, more arguments than it takes, a number that is not one, a line that fits no form of the command (an argument or an option the form needs and the line does not give, an option of another form, two options of a group); the reason and the usage of the command go to stderr, nothing to stdout |

A line that holds `--json` gets exactly one JSON document on stdout whatever happens, printed once the outcome
is known: the document of the command, or an error document; stderr keeps its text and the exit codes stay.

```
{
  "error": {
    "kind": "usage",
    "message": "lab copy needs --entity (form lab.copy.entity)",
    "form": "lab.copy.entity",
    "usage": [
      "thcli lab copy <root> <map.omp> --entity <id|name> [--position <x,y,z>] [--id <id>] [--keep-name] --out <copy>",
      "thcli lab copy <root> <file>|<chunk> [--chunk <chunk>] [--id <id>] --out <copy>"
    ]
  }
}
```

`kind` is `usage` for a wrong call (exit 2: a line that fits no form, an unknown command or subcommand, a
refusal of the parser), `failed` for a command that ran and failed (exit 1) and `internal` for a fault of the
tool (exit 1); `message` is the text stderr prints behind `error:` (for an unknown command its line). A wrong
call adds `form`, the id of the form nearest the line (null when the line names no command or subcommand or the
parser refused it), and `usage`, the usage of each form of the command (none for an unknown command). A run that
ends with a code other than 0 always carries `error`, and stderr carries the same message behind `error:`, with
`--json` or without. A command that fails with a result of its own keeps the result beside `error` in the one
document: `export` its report when an asset could not be written (the message says how many), `lab rewrite`
its members when the copy is not the image it is compared with (the message says where it differs).

`thcli help --json` prints the manifest, one JSON document from which a script or a program that drives the
tool learns the commands; `thcli help <command> [<subcommand>] --json` (or `--help --json` behind the
command) prints the part of one command, equal to its place in the whole. The members, which stay:

- `tool` (`"thcli"`), `version`, and `contract`: a number that goes up whenever the command line or an
  output changes in a way a program that drives the tool would notice;
- `exitCodes`: `code` and `meaning` of 0, 1 and 2;
- `kinds`: `name` and `meaning` of each kind of value;
- `commonOptions`: the options every command takes, each as an option below;
- `commands`: each with `name`, `summary`, `forms` and `subcommands` (those of `lab` and `mod`, with the
  same members; a command with subcommands has no forms of its own).

A form has `id` (stable: `lab.set.walk`), `usage` (one line), `description`, `arguments`, `options`, `json`
(whether it takes `--json`: every form does but those of `serve`, whose stdout carries the messages of the
protocol), `writes` (whether it writes a file or a folder) and `written` (the arguments and
options that name what it writes, as the usage spells them: `<out.tga>`, `--out`). An argument has `name`,
`spelling` (as the usage spells it), `kind`, `required` and `meaning`, in the order the command takes them.
An option has `name` (without the dashes), `kind`, `placeholder` (its value as the usage spells it, empty for
a flag), `choices` (the values of a choice), `required`, `repeatable`, `group` (the options of a form of which
exactly one is given share a group, empty for the others) and `meaning`.

The kinds: `flag` (an option without a value), `game-root` (the folder of an installation, read only), `file`
(a file the command reads), `file-or-root` (a file, or a game root that stands for a file of it), `folder` (a
folder the command reads files under, the `--read` of `serve`), `file-chunk` (a file the command reads and a
chunk in it, `<file>|<chunk>`: the record of `lab`, `texture --from`), `cache` (a folder the command keeps an
index in and writes it to when it is stale), `out-file` and `out-folder` (what the command writes), `number` (a
whole number: decimal, or hexadecimal behind `0x`, with a sign in front if any; a leading zero does not make it
octal, `010` is ten and `08` eight), `text` and `choice`. Every value of the kind
`number` is read by that one rule; an option that takes a range (`--seed` 0 to 255, `--id` above zero) says so
when the value lies outside it.

A form whose `writes` is true writes on every run that ends with 0, and one whose `writes` is false never
writes: `map` writes its CSV in the form `map.csv`, `texture` its picture in the form `texture.tga`. Two
things stay as they are and say so in their meaning: `export --dry-run` writes no export, and a `cache` folder
is written whenever its index is stale, by any form.

### Look at the installation

```powershell
thcli scan $game                          # content files by kind
thcli catalog $game --kind sound --search beetdeath   # the asset catalog, filtered
thcli info $pack                          # header and records of a pack, a map or a media file
thcli info "$game\lightset2.dta"          # a pack of the console build, unpacked on the fly
thcli dump $pack --depth 1                # structure tree of any list based file
```

```
2450 content files under <game root>
  resource pack: 192 files, 3 248 634 887 bytes
  map: 37 files, 58 909 743 bytes
```

```
sound  beetdeath01  [FIRE_BEETLE]SFX\10  Character Beetle.prp
sound  beetdeath02  [FIRE_BEETLE]SFX\11  Character Beetle.prp
```

```
lightset2.dta: packed resource pack (1 094 bytes)
  packed     : 1 026 bytes of LZX in blocks of 1 024, 2 009 bytes unpacked
  console    : item 5555 - the values inside the lists are big endian
  title      : CS_gates
```

`scan --json` gives `root`, `files` (their count) and `kinds` (each `kind` with its `files` and `bytes`), with
`--list` also `list`, each file with its `kind`, `bytes` and `path`. `dump --json` gives `file`, `offset`, `end`
and `tree`; `lab tree --json` the file or the record (`file`, `chunk`, `name`, `offset`, `size`, a record also
`class` and `fields`) and `tree`. A node of the tree has `id`, `offset`, `size`, `type` (`list`, `record`,
`string`, `int32`, `floats` or `raw`), `name` (as the schema names it, empty where it does not), a leaf its
`value` as the text shows it, a list or a record its `entries` and a record its `class`, then `children` and
`cut`, whether `--depth` or `--children` left nodes below it out; the tree is cut where the text is. The
markdown table of `lab schema --class <c> --markdown` is a form of its own (`lab.schema.markdown`, both options
required); with `--json` its document holds `class` and the table as one string, `markdown`.

Seven loose files in the root of the installation (`lightset1.dta` to `lightset6.dta` and `diffuse1.clr`)
are packs of the console build written through its compressor. Every command that takes a pack, and the
Format Lab, reads them as the pack inside.

### Models, pictures, sound, video

```powershell
thcli model $pack "[FIRE_BEETLE]OBJ\10"        # skeleton, mesh slots, animations
thcli texture $pack "[FIRE_BEETLE]TX\9" out.tga # size, mips, faces; with a file name, the picture
thcli texture $pack "[FIRE_BEETLE]TX\0" --picture brick.png --out Beetle.prp   # the picture replaced in a copy
thcli texture $pack "[FIRE_BEETLE]TX\0" --from "$game\Resources\Props Elf.prp|[ELF_PROPS]TX\0" --out Beetle.prp
thcli texture $pack "[FIRE_BEETLE]TX\0" --picture brick.png --picture-size --format dxt5 --out Beetle.prp
thcli texture $pack "[FIRE_BEETLE]TX\0" --add Brick.dds --picture brick.png --out Beetle.prp  # a texture added
thcli material $pack "[FIRE_BEETLE]MAT\0"     # the slots of a material and the textures they name
thcli material $pack "[FIRE_BEETLE]MAT\0" --slot colour --texture "[FIRE_BEETLE]TX\2" --out Beetle.prp
thcli sound $pack "[FIRE_BEETLE]SFX\10"        # codec, rate, channels, frames, loop
thcli video "$game\Video\Attract.bik"          # size, frame rate, frames, audio track
thcli video "$game\Video\Attract.bik" --frame 100 frame.tga   # one decoded frame
```

```
model      : Green_Beetle  ([FIRE_BEETLE]OBJ\10)
skeleton   : 43 bones, roots Root, skinned
meshes     : 2
animations : 1
  [FIRE_BEETLE]ANIM\1  Run  13 frames, 39 tracks at 15.000150 fps
```

```
sound      : beetdeath01  ([FIRE_BEETLE]SFX\10)
container  : wav
codec      : IMA ADPCM 4 bit
rate       : 48000 Hz
```

`extract` writes the bytes of a record as the pack stores them, which is the way to hand one record
to another program:

```powershell
thcli extract $pack "[FIRE_BEETLE]SFX\10" beetdeath01.bin
thcli extract $pack --all raw\                 # every main list record
```

### Maps and cutscenes

```powershell
thcli map $map                                 # terrain, camera, environment, resources, scripts, map states,
                                               # the scripts a stage can be made of, in the order laid
thcli map $map --entities --root $game --csv entities.csv   # the placed objects, named from their templates
thcli map $domain --root $game                 # with the root: the environment zones, their presets and radii
thcli map $map --calls                         # the calls of its scripts and the arrows they draw
thcli map $tower --entities --root $game --stage "_S03_Fixed,_S03_M01_Lvl1"   # at a stage of the story
thcli map $tower --stage "_S03_Fixed,CS Buyable - OnEnd CS" --ints Buy_Throne=3   # with the meta ints it reads
                                               # (--save-slot <slot> reads them from a save slot of a profile)
thcli cutscene $map                            # the cutscene bodies of the map
thcli cutscene $map FATTY --root $game --lang English       # one scene, event by event, lines as text
```

The meta ints of `--ints` and `--save-slot` are those of every script of the stage alike: a script that writes one
does not change what the next script of the stage reads. A slot keeps the flags of `GetMetaBool` in the same table, so
an int given decides the flag of its name too: 0 is false, any other number true (`--ints Buy_R_PQ01=1` buys the
botanical garden of the private quarters); a flag whose name is not given stays not known, and its sites are listed
as undecided. Inside a script a read the script can write before it
(`SetMetaInt` or `SetMetaBool` of that name, of a name made at run time, or a call of a function not known at the
call, a global the script itself gives anything but a function it makes, as `Alias = SetMetaInt`) is not known, and
the sites it decides are listed as undecided; a function the script makes itself writes what its body writes; a
function the script does not make, a global another chunk makes, is taken to write nothing, and a global given
through the table of globals (`_G.Alias = SetMetaInt`, `setfenv`) is not followed. A script that takes `SetState` as a
value (`Alias = SetState`, `local S = SetState`, `pcall(SetState, ...)`) may set any piece anywhere: each such read is
listed among the sites read at run time (`SetState taken as a value, which may set any piece`, with the pieces the script lays), and no piece of that script is laid as the
last of two numbers; one reached through `_G` or `setfenv` is not seen.

```
map        : SlaveCamp  (D1_SUB1_MAP1)
size       : 512 x 512  terrain 512 x 512  water level 16
environment: Environment Halfling - WorkCamp (id 159383553, pack 38)
states     : 3 map states, start DEFAULT, music Halfling_Tunnel_Dimly_lit.mp3
  Default  30 layers: 0 on, 6 off, 24 as they are
  SubConquered  29 layers: 4 on, 0 off, 25 as they are
```

```
zones      : 16 environment zones (16 of 16 entities with a template of the resource table), 6 presets (16 found); 7 with radii of their own, 9 take the Range Start/End of their preset; outer radius 30..80
  33557637  BASE  -  Env Halfling Red -> Halfling Surface Red  range 40..60 (preset)
  33555560  BASE  -  Env Halfling  Elf entrance -> Halfling Elf Entrance  range 10..30
```

```
  name                     tracks  events  length     hooks  centre
  CS1_START                1       5       6.00 s     3      -
  FATTY                    1       35      15.00 s    2      -
```

### Scripts and text

```powershell
thcli script $map                              # every chunk of the map: its kind, lines, bytes and selector
thcli script $map c_open_gate --source         # Lua 5.0 source decompiled from the byte code
thcli script $map c_open_gate                  # the byte code listing, with the stored source under it
thcli script $map c_open_gate --source-file gate.lua --out SlaveCamp.omp   # the script compiled into a copy
thcli script $tower scripts36                  # a script of the map itself, item 36, by its selector
thcli script $tower "21/20/#'BASE'/32/#'JESTER_MINION'/49/#@4/20/25" --source-file c.lua --out Tower.omp
thcli text $game --search troll --lang English # string tables: TAG@SCENE ID@TEXT ID and the text
thcli quests $game --lang English              # the quest records with their strings resolved
thcli quests $game --links                     # what ties the quests: who enables, completes, counts and reads each
```

A map keeps Lua in four places: the records of item 25, named by their name (or their number where another
record carries the name); the scripts of the map itself, the items 33, 36, 45, 122, 123 and 127 (their sources
call themselves the pre load, post load, resource pack load, title and start simulation scripts); the script
events of the cutscene bodies; and the conditions of the lines a spawner can say, which keep their source alone
and no byte code. The last three are named by the walk from the main list to their block, the way `thcli lab get
--walk` follows it: a record on the way by its name where no sibling carries it and by its place where one does
(`scripts36`, `120/#'BUYABLE_CS'/20/#@1/34/30/#'Script - Bought Interface SFX'/30`). The listing prints that
selector, every form takes it, and a write goes through the edit session as any step: a condition is compiled
to be checked and its lines alone written, and a text that is no Lua is refused with the line of the compiler. A
number names a record of item 25 and nothing else.

Nothing in a quest record says what follows what: a quest is enabled, completed, counted and read by the calls
of nine functions of the script API (`SetQuestEnabled`, `SetQuestCompleted`, `SetQuestCompletedEvil`,
`SetQuestCompletedSilent`, `IncreaseQuestCounter` and the four that read). `--links` reads those calls off the
byte code of every chunk of the installation and lists them per quest: the function, the file, where the chunk
lies (a script of a map, a template of a pack, the OnCompleted chunk of a quest, a chunk of a map named by its
walk) and the line, then every call of the quest's own OnCompleted chunk. A map also keeps Lua as source alone, with
no byte code beside it: the condition of a line a spawner can say (`return GetQuestCompleted("TOWER_WIZARD2")`).
Those are compiled first and read the same way, as the place `entity condition` named by the spawner and the
line (`JESTER_MINION / line 12`); a text that does not compile is named in the totals and not read. The totals
follow: the sites by function and by place, the names no record carries, the sources that are no Lua, the quests
no site enables, completes or reads. No script is run and no flow of control is followed, so a site says that a
chunk makes the call, never under which condition. With `--json` the document holds `quests` (each with
`enabledBy`, `completedBy`, `countedBy`, `readBy` as indices into `sites`, `chunk` and `completion`), `chunks`
(each with `selector`, what `thcli script` takes, and `entity`, the id of the spawner of a condition, null
elsewhere), `sites`, `edges` and `totals` (with `notCompiled`).

```
9    D1_WORLDSTONE            Mellow Hills
     enabled by    SetQuestEnabled          Maps/Tower/Tower.omp  map script CS Intro - OnEnd - D1_WORLDSTONE  line 2
     completed by  SetQuestCompleted        Maps/domain_01/Main Domain/HalflingMain.omp  map script TUT_Worldstone_Oncommit  line 2
```

```
D1_SD1_WorkCamp@200@20     That Troll ate my brother!
```

### The system pack and the interface

```powershell
thcli shader $game                             # vertex and pixel programs, one line each
thcli shader $game Metal --disasm              # one program, instruction by instruction
thcli effect $game Char_Water_Splash           # particle effect: types, events, sprite cells
thcli action $game Overlord_Hit                # sound action: its events and the sound each plays
thcli layout $game                             # the windows of Interface.prp and the copy of each the game reads
thcli layout $game AnnounceWin                 # interface window: tree of controls where the game places them
thcli layout "$game\Resources\Interface Patch.prp" Options --json   # the same as JSON: each control with its walk, its
                                               # place in its parent and on the screen, and per picture whether it is drawn
```

```
[SHADERS]VS\0   Metal   vs_2_0  1736 bytes   82 instructions   6 constants   0 samplers  VS\Metal.fva
```

Every control of a window carries its `walk` in that JSON, the path `lab get` and `lab set` follow from the
top list of the pack: `39/21/#"Options"/1/30/#"OptionsPnl"/20/#"BackBtn"` names the window by its name, then
each control on the way down (`20` the contents of a control, `61` the pages of a tab control, `68` the scroll
bar of a memo or a list box). A name another record of the same list carries goes by its place instead,
`#@1` the second record (`Line_Top` twice in a column, `P2MultiPlayerScore` twice in the patch pack). A name
takes either quote, `#'Options'` as well, which a PowerShell line keeps inside double quotes.

### Export

```powershell
thcli export $game --out out --kind model --search Green_Beetle           # glTF with textures
thcli export $game --out out --kind texture --search Green_Beetle_Color --texture-format png
thcli export $game --out out --kind sound --search beetdeath01 --audio-format wav
thcli export $game --out out --kind map --search SlaveCamp                # scene, entities, scripts
thcli export $game --out out --text-only                                  # every string table and quest
thcli export $game --out out --kind model --dry-run                       # print the plan, write nothing
```

```
1 assets: 1 ok, 0 failed, 0 skipped
5 files, 1 481 750 bytes
report: out/report.json
```

### Format Lab on the command line

The Format Lab reads a record by `<file>|<chunk>` under the game root; a script record of the system pack
goes by the key the catalog gives it, `Resources/System.psp|script:70/92/1/0`, which `lab tree`, `lab hex`,
`lab diff` and `lab find` take and `lab set`, `lab copy` and `lab remove` refuse (a walk reaches its fields).
These commands print what the Format Lab window shows:

```powershell
$key = "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\10"
thcli lab tree $game $key                      # structure of one record
thcli lab hex $game $key                       # hex dump with the field starts marked
thcli lab stats $game --class model            # every record of a class, field by field
thcli lab unknown $game --class mesh           # only the fields the schema does not name yet
thcli lab diff $game $key "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\5"   # two records
thcli lab find $pack --text beet_hop01 --limit 3   # offsets of a value
thcli lab schema --class model                 # the known fields of a class; needs no game
thcli lab schema --class model --markdown      # the same as the field table of a format note
thcli lab rewrite $pack --out copy.prp         # the file written back from the parsed lists, byte for byte
thcli lab set $game $key --field 21 --value Bug --out copy.prp   # one field changed in a copy of the file
thcli lab set $game Maps/Tower/Tower.omp --entity 33554756 --field position --value "308.5,168.08,255.35" --out copy.omp
thcli lab set $pack --walk 28/12 --value-file sheet.xml --out copy.prp   # a field of the top list, from a file
thcli lab set "$game\Resources\System_Quests.spf" --walk "1/#27/50" --value 12 --out copy.spf   # a field of a record by its id, put in when the record lacks it
thcli lab set "$game\Resources\Interface.prp" --walk "39/21/#'Options'/1/30/#'OptionsPnl'/left" --value 300 --out copy.prp   # a control of a window by its walk
thcli lab copy $game Maps/Tower/Tower.omp --entity 33554756 --position "306.54,168.08,255.35" --out copy.omp   # a copy of an entity
thcli lab copy $game "Resources/Env Halfling.prp|[2196]0\0" --out copy.prp   # a copy of a record of a pack
thcli lab remove $game Maps/Tower/Tower.omp --entity PILLAR_BASE --out copy.omp   # an entity taken out
thcli lab add $game Maps/Tower/Tower.omp --template "Forge Torch" --position "310.5,168,262" --out copy.omp   # a new entity
thcli lab set "$game\Language\D1_MAIN.8ld" --text D1_MAIN@100@10 --language english --value "Hello" --out D1_MAIN.8ld   # a string
thcli text D1_MAIN.8ld --key D1_MAIN@100@10      # the tables of one file read back, a copy among them
```

`lab set` finds the field by the path or the name the schema gives it and reads the value by the
schema type: a number, a vector as numbers separated by commas, a string (written in Windows-1252, or
UTF-8 in the string tables of item 28), bytes as hex. Every list above the field is laid out again,
the length in front of a string and the size field 28/11 of a string table follow the new text, and
the other counts and sizes the game keeps beside a field are left as stored, which the command says
when it applies. It writes a copy and refuses a path inside the game folder; the copy is carried into
the game by hand, after a backup of the original.

An empty value for key 20 of a block that holds it alone, or keys 20 and 21 alone, takes the whole block
out in any file: `lab set <file> --walk <record>/<field>/20 --value ""` leaves the field at the zero byte the
game writes where a property is not set (a reference of a control of a window keeps no picture), the name
in 21 going with it.

`lab copy` puts a copy of an entity at the end of the list of its group with the next free id of the map
(one above the highest id of its records), the position given (the navigation cell follows it) and no
script name unless `--keep-name` asks for it; a copy of a record of a pack takes the next chunk index of
its namespace and kind and the next global id of item 19, which goes up by one. `lab remove` takes an
entity or a record out of its list; what refers to an entity by id or by name is listed and left as it is.
Both write a copy of the file, as `lab set` does.

`lab add` puts a new entity from a template (by its global id or its name) at the end of the list of a group
(`BASE` unless `--group` names one). The record is built from what the entities of the game carry: the class
bytes from the template's class, the fields every entity of that class carries with the values most of them
hold, and the id, template, position, navigation cell and rotation (`--rotation yaw,pitch,roll` in degrees,
no turn otherwise) from the command line; `--seed` adds the seed byte where the family stores one. A spawner,
a logic entity, a point light and a few rare classes are refused, since every one of them carries a field
nothing in the request fills. `lab set` on a field the record lacks puts it in at the place the records of
its class store it, and says so. A structure piece is turned by its quarter turns, field 61: a rotation set on
one that carries no field 21 is written there ("written as : field 61"), one that carries it gets both, and
a turn that is no whole quarter turn about y is refused.

`thcli mod recipe <file> --game $game --set "<locator> <field> <value>" ... --out mod` makes several
edits of one file in one go (the locator `record=<chunk>`, `entity=<id>` or `walk=<field path>`, where a
step `#<id>` names a record of a list of records by its id and `#'<name>'` one that carries no id by its name,
`walk=70/92/#7/44 1234`, and `:<type>` types a field the schema does not name, `walk=70/48:int32 5`; a value
`@<path>` read from a file; a line `copy entity=<id> [position=<x,y,z>] [id=<id>] [keep-name]`, `copy
record=<chunk> [chunk=<chunk>] [id=<id>]`, `remove entity=<id>` or `remove record=<chunk>` copies or removes
a record, `add template=<global id> position=<x,y,z> [group=<name>] [id=<id>] [rotation=<x,y,z,w>] [seed=<n>]`
adds an entity, `text=<key> <language> <text>` sets a string of the table of a pack or a `Language/*.8ld`
file, the rest of the line after the language being the text, `script=<name> @<file.lua>` compiles a script
into its record, `texture=<chunk> @<picture>` or `texture=<chunk> <pack below the game root>|<chunk>` replaces
the picture of a texture, with the words `size=picture`, `format=<dxt1|dxt3|dxt5|bgr|bgra>`, `levels=whole|top`
and `normal=turn` in front of the picture asking a texture of another shape and `faces=@<file>|@<file>|...`
giving a cube map its six faces (the rest of a line is the path of one picture), `copy record=<chunk>
chunk=<chunk> name=<name>` adds a record under a name of its own, `slot=<material> <field or role> <chunk>`
or `... <pack below the game root>|<chunk>` points a slot of a material at a texture) and writes the result
into the mod folder in the layout of the game, beside it `<file>.recipe.json`: the file, a check of its size and first and last bytes, and the edits in order; the
picture file of a texture edit goes beside it as `<file>.pictures/<name>`, and the recipe names it by that path.
With `--batch "<label>"` every `--set` line goes into one batch: one edit of the session, written to the
recipe as `{"batch": "<label>", "edits": [ ... ]}` and replayed as one; a refused line refuses them all.
`thcli mod apply <recipe.json> --game $game --out mod` replays a recipe on the file of another
installation and refuses one made for other bytes; a mod folder inside the game folder is refused.

Every form that writes takes `--json`, and its document names what it wrote in one member, `written`: an
array with an object for each file, `file` (its path) and `bytes` (its size on disk). `export` names its
folder instead: `folder`, `report` (its `report.json`), `files` and `bytes` (the totals of the report); `export
--dry-run` gives an empty array. Beside `written`:

- `extract`: `pack`; each file of `written` carries the `chunk` and the `name` of its record (the member was
  called `extracted` before contract 2);
- `texture <pack> <chunk> <out.tga>`: the report of the texture; the picture with its `face`, `mip`, `width`
  and `height`; `video ... --frame N <out.tga>`: the report of the video; the frame with its `frame` and `time`;
  `map ... --csv <out>`: the summary of the map; the CSV with its `entities`;
- `lab rewrite`: `file`, `kind`, `read` (the bytes read), `comparedWith` (`original`, or `unpacked image` for a
  console pack), `identical` and `differsAt` (the first byte that differs, null when none); a copy that differs
  ends with 1, `error` in front of these members;
- `lab set`: `file`, `record` and `flag` (null for a walk), `class`, `field` (`path`, `name`, `type`), `edit`
  (the request as a recipe keeps it), `oldValue`, `newValue`, `size` (`old`, `new`), `lists` (each list from the
  top to the field: `offset`, `size`, `entries`, `type` and `widePairs` as `old` and `new`, `relaid`,
  `formChanged`, `renumbered`), `recomputed`, `warnings`, `inserted` and `writtenAs` where they apply, and
  `readBack`, the check of the copy; with `--text`: `key`, `language`, `cells`, and `readBack` is the string
  read from the copy;
- `lab copy`, `lab remove`, `lab add`: `file`, `record`, `edit`; a copy `from`, `subject`, `class` and the
  `id` it took (an entity also `position` and `keepName`, a record its `chunk`), a removal the `references`
  that still point at it, a new entity `subject`, `template`, `id`, `group`, `class` and `fields`; then `size`,
  `lists`, `recomputed`, `warnings` and `readBack`;
- `script ... --source-file`: `file`, `script`, `place` (`map record`, `template`, `buyable`, `debug command`),
  `edit` (`{"script", "source"}`), `oldValue` and `newValue` (the sizes of the byte code), `size`, `lists`,
  `recomputed` (fields 22 and 21 of the block), `warnings` and `readBack` (`bytecodeBytes`, `instructions` and
  `lines` of the chunk read from the copy);
- `texture ... --picture`, `--from`, `--cube-face` and `--add`: `pack`, `texture` (the chunk), `name`, `edit`
  (`{"texture", "picture"}`, `{"texture", "from": {"pack", "chunk"}}` or `{"texture", "faces": [...]}`, with
  `"form"` when one was asked; for `--add` the batch of the copy and the picture), `oldValue` (the size, format
  and levels of the record), `newValue` (what the picture became), `size`, `lists` (none when every level keeps
  its byte count, the lists laid out again when the record changed its shape), `warnings` (a normal map of the
  blue kind going into a normal map unturned), `normalMapOf` (the materials of the pack that read the texture as
  a normal map), `added` (`--add`: `chunk`, `name`, `copyOf`) and `readBack` (`width`, `height`, `format`,
  `mips`, `faces` of the texture read from the copy);
- `material ... --slot`: `pack`, `material`, `slot` (its role), `edit` (`{"slot", "field", "texture": {"chunk",
  "name"}}`, with `pack` for a texture of a system pack), `oldValue` and `newValue` (the chunk and the name the
  slot named and names), `size`, `lists`, `recomputed`, `warnings`;
- `mod recipe`, `mod apply`: `file`, `size`, `edits` (each with its `label`, its `edit` and what it did, a
  batch with its `parts`), `recipe` (the recipe as written beside the file); `written` holds the file, the
  recipe and the picture files of the texture edits.

```
Character Beetle.prp|[FIRE_BEETLE]OBJ\10  "Green_Beetle"  @1946751 +6835  record (75,0,65,0), 11 fields
  [20] chunk @1946818 +23  "[FIRE_BEETLE]OBJ\10"
  [21] name @1946841 +16  "Green_Beetle"
```

### The guide

The guide of the tool says what the files of the game are and how to look at each with `thcli`, every edit
the tool makes with a line that runs and what the game was seen to take of it, how a mod is carried into the
game by hand, and the functions the scripts of the game call, each labelled fact or guess. Its pages are the
Markdown files of [guide/](guide/start.md), baked into `thcli` when it is built, so the tool prints them with
no file beside it; the archive carries the folder as well.

```powershell
thcli guide
thcli guide start
thcli guide --search "mod folder" --limit 20
```

`thcli guide` lists the pages (id, title, size, what each holds), `thcli guide <page>` prints one as it is
written, `thcli guide --search <text>` prints the lines that hold a text, case aside, each with its page, its
heading and its line. A client program of `thcli serve` reads the same pages as the resources
`towerheart://guide/<id>` (`resources/list`, `resources/read`), or through the tools `guide`, `guide_page` and
`guide_search`.

### Serve the tool to a client program

`thcli serve` speaks the Model Context Protocol on its standard streams, so that a client program can drive the
tool: every form of every command but `help` and `serve` is a tool whose input schema is made from the
description of the form, and a call runs the line of that form with `--json` as a child process of the server
and answers with its JSON document. The server is bound to one installation; without `--work` only the forms
that only read are tools, with it the forms that write are tools too and write below that folder. A path a call
reads has to lie under the game root, the work folder or a folder of `--read`, one it writes under the work
folder: the server refuses any other path value before a line runs, and the line itself is fenced to those
folders wherever it opens a file (a picture named by `@<file>` in a line of `--set` too). One call runs at a
time, within `--max-result` bytes (262 144 unless given) and `--timeout` seconds (600). It speaks the revisions
`2025-11-25`, `2025-06-18` and `2024-11-05` of the protocol, which begin with `initialize`, and `2026-07-28`,
whose requests each name their revision in their `_meta` and need no `initialize`; it tells the two eras apart
by each message, so one server serves a client of either and one of both (`server/discover` first).

Any run of `thcli` may be fenced the same way: `TH_READ_FOLDERS` names the folders it may read files under,
separated by `;`, and `TH_WRITE_FOLDER` the one folder it may write under; a file opened outside them is
refused and the run ends with 1. A fenced run keeps the index of the templates in `cache` below its folder to
write instead of the temporary folder of the user.

```powershell
thcli help serve
thcli serve <game root> --work <folder> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]
```

The page [guide/server.md](guide/server.md) says how a client starts it, the messages of each revision, how
the tools and their inputs are made, how a path is written, how the folders are held, the result of a call and
the kinds of its errors, the limits and what the server does not do.

### Options

```
common options: --verbose  --quiet  --log <file>  --help
```

`--json` replaces the text report of a command with one machine readable JSON document on stdout, for
scripting and automated checks; every form takes it, and a line with `--json` that fails or is refused gets
the error document instead.
`--quiet` lowers logging to errors only; `--log <file>` also writes every log line to that file; `--help`
prints the help of the command instead of running it.

`script` names the chunk the way the file stores it: on a map it is the name of the script record
(or its number), in a pack the chunk or the display name of the entity template that carries the
byte code; a file that is one chunk needs no name at all. Maps keep the Lua source beside the byte
code, and it is printed under the listing. `--source` prints the source decompiled from the byte
code instead of the listing (on a map the stored source follows it for comparison; packs and the
quest file keep no source, so the decompiled text is the only one). The decompiled source compiles
back to the same byte code with the compiler of the game, Lua 5.0, apart from a few chunks whose
byte code was patched by hand.

`script <file> <name> --source-file <file.lua> --out <copy>` changes a script: the text of the file (UTF-8,
or Windows-1252 when it is not UTF-8) is compiled by Lua 5.0.3 the way the stored chunk was, and the byte
code, its size and the source lines are written into a copy of the file; the copy is read back. It takes a
record of item 25 of a map, the chunk of a template of a pack (`#1` behind the name for the second chunk of
a record that holds two) and a buyable or a debug command of `System.psp`. A text that does not compile
and a character the code page lacks are refused with their line (`line 2: ...`), and so are the quest
scripts, which live twice (`System_Quests.spf` and its copy in `System.psp`). In a recipe the edit is
`script=<name> @<file.lua>`.

`texture <pack> <chunk> --picture <file> --out <copy>` replaces the picture of a texture record in a copy of
the pack: a PNG, TGA or DDS file of any size, or with `--from "<pack>|<chunk>"` another texture of the game.
The record keeps its size, its format (BGR, BGRA, DXT1, DXT3 or DXT5) and its number of levels unless asked
otherwise: the picture is scaled to the stored size, the levels are made again by halving (the mean of the
bytes, cut down, as the stored chains were made) and every level is encoded into the stored format; a DXT1
texture whose blocks hold transparent texels keeps that mode. A picture of the same format and size with as
many levels, a texture of the game or a DDS file, is copied level by level, byte for byte.

Asked, the record takes another shape and its list of levels is written anew: `--picture-size` the size of the
picture, `--format` another format, `--levels whole` the whole chain and `--levels top` its top level alone.
What is offered is what the game holds, read from the 6 893 textures of the installation by what names them:
both sides a power of two from 8 to 2048, one side at most 8 times the other; colour maps and normal maps in
all five formats, masks in DXT1, DXT3, DXT5 or BGR, specular colours in DXT1, DXT3 or BGR, the pictures of a
terrain set in DXT1, DXT3, DXT5 or BGRA and always with the whole chain; the rest is refused with the reason.
The use is told by the materials, the terrain set and the windows of the pack the texture lies in.

The channels are written as they are given: a normal map of the game keeps x in the alpha and y in the green (z
is rebuilt by the shader), so a normal map exported as a texture goes back as it was. The blue normal map a
model export writes (x in red, y in green, z in blue) goes into that layout with `--turn-normal`; given
without it to a texture the materials of the pack read as a normal map, the command says so and names the
switch. A cube map takes a DDS file with six faces (`--picture`) or six pictures (`--cube-face` six times, +X,
-X, +Y, -Y, +Z, -Z), an interface picture a picture; both keep their size and format, the 16 bit interface
pictures written as RGB565 and the keyed ones taking their colour key for every clear texel.

`texture <pack> <chunk> --add <name> --picture <file> --out <copy>` adds a texture: a copy of the texture
`<chunk>` under the next chunk of its namespace (or `--chunk`) and the name given, then given its picture,
one step of the session. `material <pack> <chunk>` lists the slots the class of a material reads and the
texture each names; `--slot <field or role> --texture <chunk> --out <copy>` points one at a texture of the
pack by its chunk and its name, or at one of a system pack (`Resources/System.psp`, `System Content1`,
`System Content2`, which the game holds on every map) as `<path below the game root>|<chunk>`; a texture of any
other pack is refused, since the game finds it only on a map that loads that pack too, and a cube map goes only
into a reflection. In a recipe the edits are `texture=<chunk> [words] @<picture>`, `copy record=<chunk>
chunk=<chunk> name=<name>` and `slot=<material> <field or role> <chunk>`.

## Exporting

`export` narrows the catalog the way `catalog` does (`--kind`, `--search`, `--expansion`) and
writes every asset it kept. Files land under `<out>/<pack>/<kind>/<name>`, mirroring the
installation, or straight into `<out>` with `--layout flat`; chunk names that no filesystem would
take (back slashes, colons, control bytes) are cleaned up first, and two assets that would
otherwise land on the same path (case-insensitively - `Attack01` and `attack01` are one file on
Windows) are told apart by a suffix on the second. `--dry-run` prints the plan such a run would
follow - every target path and which of them were renamed to avoid a collision - without writing
anything. `--no-overwrite` keeps a file already at the target path instead of replacing it. Every
run leaves a `report.json` next to the files: what was asked for, when it ran, and one entry per
asset with its status, the files written and their size. An asset of a kind no exporter reads yet
is reported as skipped, naming the task that will bring it; the exit code is 1 when any asset
failed.

Pictures go out as PNG, TGA or DDS (`--texture-format`, `--mip`, `--flip`), models as glTF 2.0
with their skeletons and clips (`--model-format`, `--embed-textures`, `--animations`) and the colours of
their vertices as `COLOR_0` - RGBA where the material of the game reads the alpha of the vertex (the
reflective and waterfall classes), RGB elsewhere, with an alpha that is not opaque kept beside it as
`_VERTEX_ALPHA` - sounds as a decoded 16 bit PCM wave file or as the record stores them
(`--audio-format`), and video as a numbered sequence of PNG pictures beside a wave file of the sound track, or as one MP4 where the
build carries encoders for one (`--video-format`). `COLOR_0` holds only what the program of the material
multiplies into the surface: a class whose programs read no vertex colour (*Fill* and the unlit *Default*)
writes none, its alpha going apart as on any other class, and the wind and tree classes light by the
red byte alone and move the vertex
by the others, so there it is the red as a grey, and each byte read as a weight goes beside it as an
attribute of its own - `_WIND_FLUTTER` (the green: a shake of the vertex about its place),
`_WIND_BEND` (the blue: a bend along the wind that grows with the height of the vertex) and
`_WIND_PULSE` (the alpha of *Wind Vertex Lighting*: a push away from a pulse); the extras of the
material name the byte each attribute holds and what the program makes of it. Every attribute of the
tool's own, its name starting with an underscore, is one float per vertex, the stored byte over 255:
the one form a reader takes for a name it does not know. The leaves of a tree are cards around points
of its crown, which the game turns to its camera every frame; a document has no camera, so each card
looks away from the upright line through the middle of its crown, tipped back by 30 degrees, and faces
that way by its normal and by the winding of its triangles: the crown shows from every side and from
above. The extras of the mesh (of the primitive, in a map scene) say so under `cards`: how many, that
the game turns them to its camera, and the layout with its angle. An OBJ (`--model-format obj`) holds the rest pose without a skin and names the material of
every part; a part the record leaves without one (a collision box) names a neutral material, mid grey
and without maps, written once into the `.mtl`, so it never takes the material of the part before it.
Scripts go out as Lua source, rebuilt from the
byte code so that the compiler of the game gives the same bytes back, one file per chunk of a map,
of an entity template or of the quest file; where the record kept the source its editor compiled, a
`<name>.stored.lua` lies beside it, and `--script-listing` adds the byte code listing. A chunk the
decompiler refuses goes out as that listing under a comment naming the reason - a warning of the
run, not a failure.

A map goes out as a glTF 2.0 scene of its landscape and its objects: the height grid as one mesh, and
one node per placed entity over the models it draws, each model written once however many copies
stand on the map. Since glTF carries no per cell texture atlas, the paint of the landscape is baked
into one picture beside the document (`--map-terrain-texture N`, zero for none) and the raw cell data
goes out with it, so a material of your own can be built from the data rather than from the bake. An
entity that draws nothing keeps an empty node with `--map-empty-nodes`. A structure piece goes out
with the model of state 0, or, with `--map-stage "<script>[,<script>]"`, of the state those scripts of
the map give it, laid in that order (the same stage `map --stage` lists and the *Stage* list of the Map
panel draws; a map that lacks one of them fails by its name), with the meta ints of `--map-save-slot <slot>`
and `--map-ints "<name>=<n>[,...]"` its scripts read; `--map-structure-state N` gives the pieces no script
sets state N. The window exports a map that is open as its tab shows it: its Structure state, its stage and
the meta ints of it (`--export` with `--open` takes the ones the switches give). A model, and every model of a
map, goes out without its helper boxes where it has another mesh, and a piece that draws the stand-in of the Tower, or a
model of helper boxes alone, goes out without a model (`drawnModel` empty); `--helper-boxes` keeps both, as an export from the window does while
*View → Helper Boxes* is on, and the table beside the scene then names the stand-in in `drawnModel`. Beside the scene lie the
entities of the map as CSV and JSON - the same table `map --csv` prints - with the lighting of the
map, its water and the counts of the run; the water of a map that stores no level is marked as the
inference it is. Anything no format exporter reads is written as the bytes of its record, exactly
as the pack stores them. The application exports the same way — select assets in the browser and
pick *Export selected...*, or *File → Export...* for the current one; the run shows up in the Jobs
panel with progress and a cancel button, and the status bar names the report when it is done.

The text of the installation belongs to no asset of the catalog: a string table is a field of a
pack or an enciphered file of its own, and the quests are read out of records. `--text` adds it to
whatever the filters selected, `--text-only` writes just it, and *File → Export text...* does the
same from the application. Every table goes out as a `.csv` (UTF-8, the two ids and the five
language columns) and a `.json` of the same shape, a table stored in a pack also as the XML the
editor wrote, and the quests as one `quests.json` with every string resolved in all five languages.
They travel through the same plan as the assets, so they carry the same layout, the same collision
handling and the same lines in `report.json`. A spreadsheet program set to a locale whose list
separator is a semicolon opens such a `.csv` as one column: it takes the file in through *Data > From
Text/CSV* with the comma as the separator, and the `.json` beside it holds the same rows.

A sequence is named `<clip>_0000.png` upwards, wide enough for the frame count, so the files sort
in playing order. The MP4 uses the encoders FFmpeg ships itself (MPEG-4 part 2 pictures, AAC
sound); a build without them reports that it cannot write one instead of leaving a file nobody
could play.

## Project file

`<name>.thproj` is a small JSON file: `gameRoot` (the installation), `outputDir` (exports) and
`cacheDir`, relative paths resolved against the project folder. Recent projects are kept in
`%APPDATA%\TowerHeart\recent.json`.

## What the tool does not do

- It does not write to the game. Packs, maps and media are opened for reading, and every export goes
  to the folder you name; the installation is never modified, patched or repacked.
- It does not contain the game. No model, picture, sound, map or text of *Overlord* is shipped in the
  archive or the repository; the tool needs an installation you own and reads it in place.
- It edits values and places, not structures. One field of a record or of a map entity is set at a
  time; an entity of a map is moved, copied or taken out in the viewport, a record of a pack only on
  the command line (`thcli lab copy`, `thcli lab remove`); new kinds of records are not made, a script is
  compiled only into the record that already holds one, what refers to a removed entity is left as it is, and an edited file is written
  into a mod folder outside the game, never over a file of the installation. The Format Lab shows
  bytes and names fields; it does not change them.
- It does not export every format it can read back: a record of a kind no exporter handles is written
  as the bytes the pack stores, and the report says so.
- It does not run the game's logic. Scripts are decompiled and listed, never executed; cutscenes are
  listed with their cameras, lines and calls, not played.
- It does not need a network connection and sends nothing anywhere.

## Licence

MIT — see `LICENSE`. The libraries the tool is built with, and the licences they are used under, are
listed in [`THIRD_PARTY.md`](THIRD_PARTY.md). Both executables carry Lua 5.0.3 (MIT, Copyright (C) 2003-2006
Tecgraf, PUC-Rio; `licenses/Lua-5.0.3.txt`), built from its released sources in `src/vendor/lua50`: it is the
compiler of the game's scripts, and an edited script is compiled with it. The game and its content belong to their owners; this
tool reads files you already have.
