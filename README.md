# TowerHeart

TowerHeart is a Windows tool for *Overlord* (2007). It opens a copy of the game installed on the machine and
reads it in place: the resource packs, the maps with every placed object, the models with their skeletons and
animations, the textures, sounds, voices, music and video, the Lua scripts, the text, the quests and the windows
of the interface. It shows them in an editor-style window, exports them to open formats, and edits them into a
mod folder that the user carries into the game by hand. It comes as two programs: `TowerHeart.exe`, the window,
and `thcli.exe`, the same readers, exporters and edits on the command line, which is also an MCP server.

![A map with the Map panel and its layers](media/map-panel.png)

![A model in the viewport, one of its clips in the Timeline](media/viewport-model.png)

![An object of a map being turned by the gizmo, its fields in the Inspector](media/edit-gizmo.png)

![The quests of the campaign as a tree](media/quest-tree.png)

## What it does

- **Look.** An asset browser over the whole installation, a viewport for models and maps (the layers of a map,
  its lighting presets, structure states and stages, an Outliner of its objects), viewers of pictures, sound,
  video, scripts and text, an Inspector that names the fields of a record, documents in tabs, and the Format Lab
  over the bytes of any file. [doc/getting-started.md](doc/getting-started.md),
  [doc/application.md](doc/application.md)
- **Export.** glTF 2.0 and OBJ models with skeletons and clips, maps as glTF scenes with a CSV of their entities,
  PNG, TGA and DDS pictures, WAV sound, video, Lua sources, text, JSON and CSV reports.
  [doc/exporting.md](doc/exporting.md)
- **Edit into a mod folder.** Fields of records and of map entities; objects of a map moved, turned, copied,
  added and removed with the mouse and a gizmo; strings, textures, material slots, the tables of the system
  pack, quests, interface windows and scripts. *Save as mod folder* writes every edited file outside the game,
  each with a recipe of its edits that `thcli mod apply` replays on another installation; the files are carried
  into the game by hand. [guide/edits.md](guide/edits.md), [guide/mods.md](guide/mods.md)
- **The command line.** `thcli` reads, exports and edits the same way, with a help made from the forms of every
  command, a manifest, and a JSON document for every form but those of `serve`.
  [doc/command-line.md](doc/command-line.md)
- **The guide.** Pages on the files of the game, every edit with a line that runs it, mods and the functions
  the scripts call, printed by `thcli guide`. [guide/start.md](guide/start.md)

## Get it and start it

1. Unpack the archive `TowerHeart-<version>-win64.zip` of a release anywhere; there is no installer. It needs
   Windows 10 version 1903 or later, a graphics driver with OpenGL 4.5, and the game installed: the tool reads
   its files and ships none of them.
2. Start `TowerHeart.exe`, pick *New project...*, point *Game folder* at the installation (the folder that holds
   `Resources` and `Maps`) and *Project folder* at a folder of your own.
3. On the command line, `thcli help` lists every form of every command and `thcli guide` the pages of the guide.

To build it from the sources, see [doc/building.md](doc/building.md).

## MCP server

`thcli serve` is a Model Context Protocol (MCP) server on the standard streams. A client program that speaks
MCP starts it as a child process and gets every form of `thcli` but those of `help` and `serve` as a tool, its
input schema made from the arguments and options of the form, and the pages of the guide as resources
(`towerheart://guide/<id>`). The server is bound to one installation: a call may read under the game root, the
work folder and the folders named by `--read`, and write under the work folder alone; without `--work` the forms
that write are no tools. Each call runs its line as a child process of `thcli`, fenced to those folders.

The entry of the server in the settings of a client names the command and its arguments, for example:

```json
{
  "command": "C:\\Tools\\TowerHeart\\thcli.exe",
  "args": ["serve", "D:\\Games\\Overlord", "--work", "D:\\Mods\\work"]
}
```

[guide/server.md](guide/server.md) says how a client starts it, the revisions of the protocol it speaks, how the
tools and their inputs are made, how the folders are held, and the errors of a call.

## Documentation

- [doc/](doc/README.md): getting started, the window and its switches, the command line, the exports, the
  limits, the build and the architecture of the code.
- [guide/](guide/start.md): the files of the game, every edit, mods, the functions of the scripts; also baked
  into `thcli`.
- [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md).

## What it does not do

- It does not write to the game: packs, maps and media are opened for reading, an export goes to the folder
  named, and an edited file goes into a mod folder outside the installation.
- It does not contain the game: no file of *Overlord* is in the repository or in the archive.
- It edits values, places and records, but makes no new kinds of records. It does not run the game's scripts:
  the Cutscenes panel plays the tracks of a cutscene on a clock, and the Lua of its events is shown, not run.
- It needs no network connection and sends nothing anywhere.

The full list is in [doc/limits.md](doc/limits.md).

## Licence and the game

MIT — see `LICENSE`. The libraries the tool is built with, and the licences they are used under, are
listed in [`THIRD_PARTY.md`](THIRD_PARTY.md). Both executables carry Lua 5.0.3 (MIT, Copyright (C) 2003-2006
Tecgraf, PUC-Rio; `licenses/Lua-5.0.3.txt`), built from its released sources in `src/vendor/lua50`: it is the
compiler of the game's scripts, and an edited script is compiled with it.

TowerHeart is not made, endorsed or supported by the publisher or the developer of *Overlord*, and the name of
the game belongs to its owner. No file of the game is in the repository or in the archive: the pictures of
`media/` are frames of the tool's window over a copy of the game, and the tool reads the copy the user has.
