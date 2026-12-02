# Third-party software

TowerHeart itself is MIT licensed (see `LICENSE`). This file lists everything else that goes into a build
or into the tests, with the licence it is used under and how it is linked.

Versions and licences of the vcpkg packages are read from the installed packages: the version from
`vcpkg_installed/vcpkg/status`, the licence from the `copyright` file of the port
(`vcpkg_installed/x64-windows/share/<port>/copyright`). The baseline is pinned in `vcpkg.json`.
Triplet `x64-windows`: libraries that vcpkg builds as shared are DLLs, the rest is header-only or static.

## Packages from vcpkg

| Package | Version | Licence | Linking | Used for |
|---|---|---|---|---|
| glm | 1.0.3 | MIT (the port offers it beside the Happy Bunny licence) | header-only | vector and matrix maths |
| glad | 0.1.36 | MIT; the Khronos API files it is generated from: Apache-2.0 and the Khronos MIT-style licence of the EGL headers | static library | OpenGL 4.5 loader |
| nlohmann-json | 3.12.0 (port 2) | MIT | header-only | JSON reports, project files |
| stb | 2024-07-29 (port 1) | MIT or public domain, at your choice (we take MIT) | header-only | `stb_image` (the PNG reader of a texture edit and of the tests), `stb_image_write`, `stb_dxt` (the DXT block encoder), `stb_image_resize2` (a picture scaled to the size of a texture) |
| cxxopts | 3.3.1 (port 1) | MIT | header-only | command line of `thcli` |
| minimp3 | 2021-11-30 | CC0 1.0 | header-only | MP3 decoding |
| drlibs | 2026-03-03 | public domain (Unlicense) or MIT No Attribution, at your choice (we take MIT-0) | header-only | `dr_wav` |
| catch2 | 3.15.3 | BSL-1.0 | static library, tests only | `th_tests`; never shipped |
| ffmpeg (feature `video`) | 9.0.1 (port 1) | LGPL-2.1-or-later | dynamic: `avcodec`, `avformat`, `avutil`, `swscale`, `swresample` DLLs | Bink video decoding and MP4 export |

Packages vcpkg installs only because a port above needs them, none of which ends up in a TowerHeart binary:
`egl-registry` 2025-05-27 and `opengl-registry` 2026-08-03 (Khronos headers and registry files, glad's
generator input), `vcpkg-cmake` 2025-08-07, `vcpkg-cmake-config` 2026-07-21, `vcpkg-cmake-get-vars` 2025-05-29,
`vcpkg-pkgconfig-get-modules` 2024-04-03, `vcpkg-tool-meson` 1.9.0 (port 10), `pkgconf` 3.0.3 and
`ffmpeg-bin2c` 9.0.1 (build tools).

### FFmpeg

FFmpeg sits behind the vcpkg feature `video` (CMake option `TH_WITH_FFMPEG`, **off by default**), so a default
build does not contain it. With the feature on:

- The port is configured without `--enable-gpl`, `--enable-version3` and `--enable-nonfree`: the five installed
  DLLs report `license: LGPL version 2.1 or later`, so the whole of FFmpeg is used under the LGPL 2.1+.
- It is linked **dynamically** (import libraries, DLLs next to the executables), so it can be replaced with a
  rebuilt copy of the same version. TowerHeart does not modify it.
- A binary distribution with the feature on must ship the DLLs together with the licence text of the `ffmpeg`
  port and point to the FFmpeg source (<https://ffmpeg.org>).

## Qt 6

| Component | Version | Licence | Linking |
|---|---|---|---|
| Qt 6: Core, Gui, Widgets, OpenGLWidgets, Svg, Multimedia (and Network, OpenGL, which these pull in) | 6.12.0 (installed outside vcpkg) | LGPL-3.0-only | dynamic, DLLs deployed next to `TowerHeart.exe` |

Qt is offered under `LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only` (the SPDX line
of its headers); TowerHeart uses it under the **LGPL v3**, linked dynamically, unmodified. A binary
distribution must carry the LGPL v3 text together with the text of the GNU GPL v3, whose terms the LGPL v3
adds its permissions to (section 4 b of the LGPL v3 asks for both with a combined work), state that Qt is
used, and point to the Qt sources (<https://download.qt.io>, <https://doc.qt.io/qt-6/lgpl.html>); because the
DLLs are separate files, the user can replace them with their own build of the same Qt version.

The release archive (`scripts/package.ps1`) ships `windeployqt` output for the application, without the D3D and DXC
compilers (the viewport uses OpenGL), the software OpenGL fallback and the translations. Next to the Qt DLLs it
contains:

- The third-party code Qt bundles into its libraries and plugins: the Qt build of this installation uses its
  own copies of PCRE2, FreeType, HarfBuzz, libjpeg-turbo, libpng and zlib, the image format plugins carry
  libtiff and libwebp, and the modules hold smaller pieces (hash functions, the Unicode data, the OpenGL and
  Vulkan headers, and others). The software bill of materials of the Qt installation (`sbom/*.spdx`) lists 52
  such components in the modules and plugins the archive ships, Qt's FFmpeg among them;
  `licenses/Qt-third-party-notices.txt` gives each with its version, copyright lines, licence, the place its
  source is published and the files of the archive that hold it, and the text of every licence the bill
  names by a `LicenseRef-` identifier. It is made from those files and changes with the Qt version.
  The licences it names by an identifier of the SPDX licence list (BSD, MIT, Apache 2.0 and the others, 25 in
  all) are given once each, with the text the SPDX licence list publishes, in `licenses/spdx/<identifier>.txt`
  (the table below says where each was taken).
- `multimedia/ffmpegmediaplugin.dll` with the FFmpeg 8.1.2 DLLs of Qt (`avcodec-62`, `avformat-62`, `avutil-60`,
  `swscale-9`, `swresample-6`; they report `license: LGPL version 2.1 or later`). This is Qt's own copy and is
  separate from the vcpkg FFmpeg above. It is in every archive, so the text of the LGPL 2.1
  (`licenses/spdx/LGPL-2.1-or-later.txt`) is in every archive too, whether or not the build has `video`.
- The Microsoft Visual C++ runtime (`vcruntime140*.dll`, `msvcp140*.dll`, `concrt140.dll`), which Microsoft
  allows to be redistributed with an application, so that the archive starts on a machine without it.

The archive also carries `LICENSE`, this file, and a `licenses/` folder: the LGPL v3 text (`LGPL-3.0.txt`, for Qt)
and the GPL v3 text it refers to (`GPL-3.0.txt`), the notices of the code Qt bundles
(`Qt-third-party-notices.txt`) with the texts of the licences they name by an SPDX identifier (`spdx/`),
the licence of Lua 5.0.3 (`Lua-5.0.3.txt`, the compiler linked into both
executables) and the `copyright` file of every vcpkg package that ends up in the binaries (`glm`, `glad`,
`nlohmann-json`, `stb`, `cxxopts`, `minimp3`, `drlibs`, and `ffmpeg` when the build has the `video` feature,
whose file holds the text of the LGPL 2.1).

## In the repository

| Item | Where | Licence | Used for |
|---|---|---|---|
| Lua 5.0.3 (core and `lauxlib`, byte for byte as released) | `src/vendor/lua50` | MIT, Copyright (C) 2003-2006 Tecgraf, PUC-Rio (`COPYRIGHT` in the same folder; the same text as `licenses/Lua-5.0.3.txt`, which the archive ships) | the compiler of the game's scripts: a static library that `th_script` links, so `thcli.exe` and `TowerHeart.exe` compile an edited script with it; the tests compare the decompiler against it |

`licenses/LGPL-3.0.txt` and `licenses/GPL-3.0.txt` are the texts of the GNU LGPL v3 and GPL v3 as the Free
Software Foundation publishes them, `licenses/Qt-third-party-notices.txt` the notices of the code inside Qt and
`licenses/Lua-5.0.3.txt` the licence of Lua 5.0.3, kept for the archive; they are licence texts, not code.

The files of `licenses/spdx/` are the plain-text files of release v3.29.0 of the SPDX licence list data
(tag `v3.29.0` of <https://github.com/spdx/license-list-data>, commit
`31ba1a50e5397e00a304dbadc76531740e89ee48`), each taken unchanged from
`https://raw.githubusercontent.com/spdx/license-list-data/v3.29.0/text/<identifier>.txt`:

| Identifier | Bytes | SHA-256 |
|---|---|---|
| `Apache-2.0` | 10280 | `074e6e32c86a4c0ef8b3ed25b721ca23aca83df277cd88106ef7177c354615ff` |
| `BSD-2-Clause` | 1267 | `f32fb3b417a194167cfad068223fc975ba96c5960513a10f66a3c28720aec1df` |
| `BSD-3-Clause` | 1460 | `5a93d5831e1297ab10fe643e1a631e83be392896da14ee2951285a79012df69d` |
| `BSD-Source-Code` | 1301 | `1f1b677d26ab73e159a55c3a914cf12d888e18a9d0d469fedab4aa6e5a48b1c0` |
| `BSL-1.0` | 1338 | `84c6ef3ea9e3254a54d0acf5d3e0c61ae011b8fef7dd6940591cf060e6380a8f` |
| `CC0-1.0` | 7048 | `a2010f343487d3f7618affe54f789f5487602331c0a8d03f49e9a7c547cf0499` |
| `FTL` | 5979 | `ced6622122ce451cb1ea0c3c3f507a640e2a44c075c04900ddd9fae8acb5369f` |
| `GPL-2.0-only` | 17337 | `aaf135472f81c5b4a0dca9367e5bb5e9750032b5bebe5442b36e4c0a47430df3` |
| `HPND` | 1187 | `4d9ae4a36816338dfa153d1d6f92645c45f25eaa46908d3096922e2431fb571e` |
| `HPND-sell-variant` | 1102 | `235abc578371bf9861e3d6eee0a9ad16228f9be18408e17fc569c6a98ba69d5f` |
| `IJG` | 4244 | `7658542977bfdced9e1059a6c934ce4281de76d103b831007b825917dc62511a` |
| `Imlib2` | 2002 | `19d21c4402df7020d631511274d991393267fd56b59aa014c0be90becd7631e4` |
| `ISC` | 737 | `521c6f0ed8e64736684f89843d16a4df6b4b7449acbcfc6ca6630a3037ca8c53` |
| `LGPL-2.1-or-later` | 26001 | `5749785c8bdefafcb5d798270ed0a967036fe2ca63dcedade1627565dfef81d2` |
| `Libpng` | 4218 | `7667a8c88c7a63690244988d626bcddd27ed895526e2c3ab1a9adb463a5fa287` |
| `libpng-2.0` | 1551 | `f207d0f7375b977f76ce2437962c1c12a646f15cda3df48d5472ac95eb68e8ff` |
| `libtiff` | 1139 | `a6ecaa20c8c1b7a8215ed05e5f58764f821596e36d31acc05282c6154cf0dc44` |
| `MIT` | 1078 | `b05785f9f18e6716bab63424b11454513b9943a222595b70411009202fc592b5` |
| `MIT-0` | 915 | `59746d6285ffa44bfc7ecada352aa5d6a20dc8eab418a60ce091cc739012c135` |
| `MIT-open-group` | 1136 | `d5942d51b7e079b0eab4d6f9e06f1b8625f918b8802117a9c3127c004c5df9b6` |
| `MPL-2.0` | 16727 | `66a3107d5ad6a058aab753eaac2047ccb2ed0e39465dd0fe5844da3e300d5172` |
| `Unicode-3.0` | 1995 | `f7db81051789b729fea528a63ec4c938fdcb93d9d61d97dc8cc2e9df6d47f2a1` |
| `Unlicense` | 1211 | `0bdebfeda07d45dada625ae1317c6f833186e798b171d0db640bcf32e92a8240` |
| `X11` | 1338 | `e1963c9958b93bc2578b34f8ae22cfe205e8c0e7d5be7235cfdbdefbf92a5423` |
| `Zlib` | 838 | `bfb1112d49db5b1daecdfef24bd7e2f3ea0bafb33aa67aa0ab51e2bf8407c03d` |

This is the only third-party source in the repository. The check: a search for licence and copyright notices
(`Copyright`, `SPDX`, `Licensed under`, `Permission is hereby`) under `src/`, `tests/`, `scripts/`, `cmake/` and
`.github/` finds files only in `src/vendor/lua50`.

## Fonts, icons and other resources of the application

- **Fonts**: none are embedded. The interface uses the fonts of the system (`QFontDatabase` system and
  fixed-width fonts).
- **Icons**: the 34 SVG files in `src/app/resources/icons` (application icon, window buttons, asset kinds,
  toolbar actions) were written for TowerHeart as plain monochrome paths and are covered by the project
  licence. No icon set is copied.
- **Game content** (models, textures, sounds, text, scripts) is not part of the repository or of any
  distribution: the tool reads an installation of the game that the user already has.
