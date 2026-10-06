# TowerHeart

Asset studio for *Overlord* (2007). Point it at an installation of the game and it indexes every
resource pack, map and media file, shows the content in an editor-style window (OpenGL viewport,
asset browser, inspector, console, and a Format Lab document over the raw bytes) and exports it to open formats — models with skeletons and
animations, textures, maps with all placed objects, sounds, videos, scripts.

Status: early. The core libraries, the command line tool, the catalog and the Qt shell (launcher,
main window, asset browser, inspector, OpenGL viewport) work on the whole game, and the export
pipeline writes assets as they are stored; the format exporters (glTF, images, media, tables) are
next.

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
src/cli         thcli — scan / info / dump / map / catalog / extract / export / model / texture / script / lab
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
Windows 10 version 1903 or later; the `package` job of the CI workflow builds one from every push and
keeps it as an artifact.

## Running

`TowerHeart.exe` opens the launcher: pick a recent project, create one from a game installation
folder (the one with `Resources/` and `Maps/`) or open a `.thproj` file.
`TowerHeart.exe <project.thproj>` skips the launcher.

The Format Lab document opens from the context menu of the asset browser or the content tree, from
*View → Format Lab*, or from a switch of its own:

```powershell
TowerHeart.exe <project.thproj> --lab "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\10,select=34"
TowerHeart.exe <project.thproj> --lab "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp,find=f32:16:16,view=find"
```

The asset key comes first; the fields behind it are `view=hex|tree|stats|find`, `select=<field path>`,
`find=f32:lo[:hi]|i32:N|bytes:<hex digits>|text:<string>` and `offset=N`. A key with no chunk opens the
whole file: the top list of a pack, the main list of a map.

## Command line

```
thcli scan <game root>                  content files of the installation
thcli info <file> [--json]              header and record summary of a pack / map / media file
thcli dump <file> [--depth N]           structure tree of any list based file
thcli map <file.omp> [--entities] [--json]   terrain, groups, entities, camera, references, scripts,
                                            map states and the start state
    [--calls]                               the calls of its scripts and the arrows the spatial ones draw
    [--root <gameRoot>] [--csv <out.csv>]   --root resolves template names/models and the environment
                                            zones with their presets and radii, --csv writes entities
thcli catalog <game root> [--unknown] [--json]   asset catalog of the whole installation
thcli extract <pack> <chunk> [<out>]     raw bytes of one main list record
thcli extract <pack> --all <outDir>      raw bytes of every main list record
thcli export <game root> --out <dir>     export assets of the catalog and write report.json
    [--kind name] [--search text] [--expansion] [--layout mirror|flat] [--no-overwrite] [--dry-run] [--cache dir] [--json]
    [--texture-format png|tga|dds] [--mip N] [--flip]   pictures
    [--model-format gltf|glb] [--embed-textures] [--animations own|all|none]   models
    [--audio-format wav|stored] [--video-format png-sequence|mp4]   sounds and video
    [--script-listing]                                  a byte code listing beside every script
    [--map-terrain-texture N] [--map-empty-nodes]       maps: the baked landscape picture, nodes for entities that draw nothing
    [--text] [--text-only]                              the text of the installation, with the assets or alone
thcli model <pack> <chunk> [--root <gameRoot>] [--json]    skeleton, mesh slots, animations
thcli texture <pack> <chunk> [<out.tga>] [--face N] [--mip N] [--json]   size, mips, faces, colour key
thcli script <file> [<name>] [--source] [--json]    Lua 5.0 byte code listing, or the source decompiled from it
thcli shader <game root|System.psp> [<name|chunk>] [--source] [--json]   the vertex and pixel programs of the
                                         system pack: profile, inputs, samplers, constant table, console build
thcli lab tree <root> <file>|<chunk>     structure tree of one record
thcli lab hex <root> <file>|<chunk>      hex dump with the field starts of the record marked
thcli lab hex <file> [--offset N] [--end N] [--width N]
thcli lab stats <root> --class a,b,c,d   every record of a class, field by field: how many carry it,
    [--path a.b] [--field N] [--cache dir] [--json]  its sizes, the kind of its bytes, i32/f32 ranges
                                         and the most frequent values; --class also takes an asset
                                         kind name, --path descends into a nested list first
thcli lab diff <root> <key A> <key B>    two records: only A, only B, same, or the first byte that differs
thcli lab find <file> | <root> <key>     offsets of a value: --f32 lo[:hi] | --i32 N | --bytes 4f4e |
    [--fields] [--aligned] [--ignore-case] [--limit N]   --text <string>; --fields looks only inside
                                         the leaf fields of the list tree and names the field
thcli lab schema [--class <name|a,b,c,d>]   classes of the schema, or the fields of one class; no
    [--json] [--markdown]                game root needed; --markdown prints the field table a
                                         format note carries, path/name/type/confidence, one class
                                         at a time

global options: --verbose  --quiet  --log <file>  --json (info / map / catalog / extract / export / model / texture / script / lab)
```

`script` names the chunk the way the file stores it: on a map it is the name of the script record
(or its number), in a pack the chunk or the display name of the entity template that carries the
byte code; a file that is one chunk needs no name at all. Maps keep the Lua source beside the byte
code, and it is printed under the listing. `--source` prints the source decompiled from the byte
code instead of the listing (on a map the stored source follows it for comparison; packs and the
quest file keep no source, so the decompiled text is the only one). The decompiled source compiles
back to the same byte code with the compiler of the game, Lua 5.0, apart from a few chunks whose
byte code was patched by hand.

`--json` replaces the text report with a single machine readable JSON document on stdout, for
scripting and automated checks. `--quiet` lowers logging to errors only; `--log <file>` also writes
every log line to that file.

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
with their skeletons and clips (`--model-format`, `--embed-textures`, `--animations`), sounds as a
decoded 16 bit PCM wave file or as the record stores them (`--audio-format`), and video as a
numbered sequence of PNG pictures beside a wave file of the sound track, or as one MP4 where the
build carries encoders for one (`--video-format`). Scripts go out as Lua source, rebuilt from the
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
entity that draws nothing keeps an empty node with `--map-empty-nodes`. Beside the scene lie the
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
handling and the same lines in `report.json`.

A sequence is named `<clip>_0000.png` upwards, wide enough for the frame count, so the files sort
in playing order. The MP4 uses the encoders FFmpeg ships itself (MPEG-4 part 2 pictures, AAC
sound); a build without them reports that it cannot write one instead of leaving a file nobody
could play.

## Project file

`<name>.thproj` is a small JSON file: `gameRoot` (the installation), `outputDir` (exports) and
`cacheDir`, relative paths resolved against the project folder. Recent projects are kept in
`%APPDATA%\TowerHeart\recent.json`.

## Licence

MIT — see `LICENSE`. The libraries the tool is built with, and the licences they are used under, are
listed in [`THIRD_PARTY.md`](THIRD_PARTY.md). The game and its content belong to their owners; this
tool reads files you already have.
