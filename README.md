# NoAdZip

**English** | [한국어](Docs/README.ko.md)

No Ads. No Fees. Just Compression.

A desktop archive extractor built with Qt Widgets.

> Work in progress: the app structure is in place, but no archive format is supported yet.

## Build

You need Qt 6.12 (Widgets), CMake 3.25 or later, and Ninja. On Windows, install the MinGW 64-bit kit of Qt.

| Command | Result |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`, ready to run on PCs without Qt |

On Linux and macOS, add a prefix to the preset name: `linux-debug`, `linux-dist`, `macos-release`, and so on. These have not been tested yet. `clang-debug` builds with Clang on Windows.

The presets find the newest installed Qt and its matching compiler automatically. If Qt is not in a default location (`C:/Qt` to `F:/Qt`, or `~/Qt`), set the `QT_ROOT` environment variable to the Qt folder. In VSCode, choose a preset with `CMake: Select Configure Preset`.

`build/debug` and `build/release` do not include the Qt DLLs, so start them from VSCode. To run the app by double-clicking, use `build/dist`.

To edit the UI, open `Design/*.ui` in Qt Designer (`6.12.1/mingw_64/bin/designer.exe` in the Qt folder).

## Folders

```
CMake/             Toolchain file that finds Qt and its compiler
Design/            Qt Designer screens (appearance only)
Licenses/          Licenses of third-party code
Res/               Icons, strings for each language, style sheet
Src/
  main.cpp         Entry point
  App/             Service wiring (NApplication)
  Ui/              Windows and models
  Core/            Archive entries, format backends, and the job runner
  Manager/         App-wide shared services (string table)
  Util/            Data paths, common helpers
  System/          App-wide constants (name, version) and settings
```

Each folder under `Src/` is split into `Inc` (headers) and `Src` (sources). See [AGENTS.md](AGENTS.md) (in Korean) for the detailed working rules.

## Data

Settings are stored in `%APPDATA%/NoAdZip`. Set the `NOADZIP_HOME` environment variable to use a different folder.
