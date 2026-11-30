# TowerHeart

Asset studio for *Overlord* (2007). Point it at an installation of the game and it indexes every
resource pack, map and media file, shows the content in an editor-style window (OpenGL viewport,
asset browser, inspector, console, and a Format Lab document over the raw bytes) and exports it to open formats — models with skeletons and
animations, textures, maps with all placed objects, sounds, videos, scripts, text.

It comes as two programs: `TowerHeart.exe`, the window, and `thcli.exe`, the same readers and exporters
on the command line.

![A model of the game in the viewport, its animations in the timeline](media/viewport-model.png)

## Documentation

The documentation of the tool is in [doc/](doc/README.md) and the guide in [guide/](guide/start.md).

## Licence

MIT — see `LICENSE`. The libraries the tool is built with, and the licences they are used under, are
listed in [`THIRD_PARTY.md`](THIRD_PARTY.md). Both executables carry Lua 5.0.3 (MIT, Copyright (C) 2003-2006
Tecgraf, PUC-Rio; `licenses/Lua-5.0.3.txt`), built from its released sources in `src/vendor/lua50`: it is the
compiler of the game's scripts, and an edited script is compiled with it. The game and its content belong to their owners; this
tool reads files you already have.
