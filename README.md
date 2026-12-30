# NoAdZip

**English** | [한국어](Docs/README.ko.md)

No Ads. No Fees. Just Compression.

A desktop archive extractor built with Qt Widgets.

> Work in progress: the app structure is in place, but no archive format is supported yet.

## Build

You need Qt 6.12 (Widgets), CMake, and Ninja.

In VSCode, run `CMake: Select a Kit`, choose `Qt-6.12.1-mingw_64-x86_64` (detected by the Qt extension), and build. In a terminal (PowerShell), use the commands below. If Qt is not installed in `C:/Qt`, change the paths.

```powershell
$env:PATH = "C:/Qt/Tools/mingw1510_64/bin;C:/Qt/Tools/Ninja;C:/Qt/6.12.1/mingw_64/bin;$env:PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/mingw_64
cmake --build build
```

The result is `build/NoAdZip.exe`. To edit the UI, open `Design/*.ui` in Qt Designer (`C:/Qt/6.12.1/mingw_64/bin/designer.exe`).

### Release

Configure with `-DCMAKE_BUILD_TYPE=Release`, build, then run `cmake --install build`. The `build/dist` folder includes the Qt DLLs, so it runs on PCs without Qt.

## Folders

```
Design/            Qt Designer screens (appearance only)
Licenses/          Licenses of third-party code
Res/               Strings for each language
Src/
  main.cpp         Entry point
  App/             Service wiring (NApplication)
  Ui/              Windows and models
  Archive/         Archive format backends and the job runner
  Core/            Settings, archive entry
  Manager/         App-wide shared services (string table)
  Util/            Data paths, common helpers
  System/          App-wide constants (name, version)
```

Each folder under `Src/` is split into `Inc` (headers) and `Src` (sources). See [AGENTS.md](AGENTS.md) (in Korean) for the detailed working rules.

## Data

Settings are stored in `%APPDATA%/NoAdZip`. Set the `NOADZIP_HOME` environment variable to use a different folder.
