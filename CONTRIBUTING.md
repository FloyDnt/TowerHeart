# Contributing

## Build and test

The tool builds on Windows with Visual Studio 2026, CMake 4.1 or later, Qt 6.12 and vcpkg; `scripts/setup_env.ps1`
installs them ([doc/building.md](doc/building.md) has the details).

```powershell
cmake --preset vs2026-vcpkg
cmake --build --preset vs2026-vcpkg-release
build\vs2026-vcpkg\bin\Release\th_tests.exe
```

The cases tagged `[game]` read an installation of the game: set `TH_GAME_ROOT` to its folder to run them, and
they are skipped without it. The full censuses of the installation are hidden under `[.sweep]` and run only when
asked for (`th_tests.exe "[sweep]"`); a filter by a tag pulls them in, so `th_tests.exe "[game]~[sweep]"` runs the
cases of the game without them. A build with warnings is not accepted: the CI builds with warnings as
errors.

## Format

The C++ sources of `src/` and `tests/` follow `.clang-format`, checked by clang-format 22.1.3:

```powershell
git ls-files -- "src/*.cpp" "src/*.hpp" "src/*.h" "src/*.c" "tests/*.cpp" "tests/*.hpp" "tests/*.h" "tests/*.c" | ForEach-Object { clang-format --dry-run --Werror $_ }
```

`clang-format -i <file>` formats a file in place. The code under `src/vendor` is kept as it was released.

## What a pull request does not carry

- No file of the game, whole or in part: no pack, map, model, picture, sound, script or text taken from an
  installation, and no test data cut out of one. A test that needs the game reads it through `TH_GAME_ROOT`;
  one that needs bytes of its own builds them in the test.
- No test that asks the network: the tool needs no connection and its tests open none.
- No test that writes below the game folder; a test writes into its own temporary folder.

## Documentation

The cover is [README.md](README.md); the pages of [doc/](doc/README.md) describe the window, the command line,
the exports, the build and the code ([doc/architecture.md](doc/architecture.md)); the pages of
[guide/](guide/start.md) describe the files of the game and every edit. A change of a command, an option or an
edit changes the page that describes it in the same pull request.
