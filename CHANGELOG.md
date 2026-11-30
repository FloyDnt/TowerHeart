# Changelog

## 1.0.0

The first release. TowerHeart opens an installed copy of *Overlord* (2007), reads it in place
and never writes into it.

- It reads the resource packs, the maps, models with skeletons and animations, materials and their shader
  programs, textures, sounds, voices and music, Bink video, Lua 5.0 scripts, string tables, quests, interface
  windows, effects and the tables of the system pack.
- The window, `TowerHeart.exe`: an asset browser, a viewport for models and maps with their layers, lighting
  presets, structure states and stages, viewers of pictures, sound, video, scripts and text, an Inspector that
  names the fields of a record, an Outliner of a map, documents in tabs and the Format Lab over the bytes of a file.
- Exports: glTF 2.0 and OBJ models, map scenes with a CSV of their entities, PNG, TGA and DDS pictures, WAV
  sound, video as pictures and sound or as MP4, Lua sources, JSON and CSV reports.
- Edits, written into a mod folder outside the game and carried into it by hand: fields of records and of map
  entities, objects of a map moved, turned, copied, added and removed with the mouse and a gizmo, strings,
  textures and material slots, the tables of the system pack, quest properties, interface windows, and scripts
  compiled by Lua 5.0.3. Each file gets a recipe of its edits that `thcli mod apply` replays.
- `thcli`: the same readers, exporters and edits on the command line, every form but `serve` with `--json`.
- `thcli serve`: a Model Context Protocol (MCP) server on the standard streams; every form of `thcli` but `help`
  and `serve` is a tool (the forms that write, given a work folder) and the pages of the guide are resources.
- The guide: pages on the files of the game, every edit, mods and the functions the scripts call, printed by
  `thcli guide`.
