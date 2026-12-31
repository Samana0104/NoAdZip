# Build

**English** | [한국어](BUILD.ko.md) | [Back to README](../README.md)

You need Qt 6.12 (Widgets), CMake 3.25 or later, and Ninja. On Windows, install the MinGW 64-bit kit of Qt.

| Command | Result |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`, ready to run on PCs without Qt |

On Linux and macOS, add a prefix to the preset name: `linux-debug`, `linux-dist`, `macos-release`, and so on. Linux was tested on Ubuntu 24.04 (all tests pass). macOS is only built by GitHub Actions. The macOS release presets make one app for Intel and Apple silicon. `clang-debug` builds with Clang on Windows.

Two more presets for Linux build the app and the tests with checks of the compiler:

| Preset | Finds |
|---|---|
| `linux-asan` | Wrong memory access and undefined behavior (ASan, UBSan) |
| `linux-tsan` | Data races between threads (TSan) |

`linux-tsan` needs a Qt that was built with `-sanitize thread`. With the normal Qt it reports many races that do not exist, because it cannot see the locks inside Qt. Install that Qt to `<folder>/<version>/gcc_64` and set `QT_ROOT` to `<folder>`. If the programs stop with `unexpected memory mapping`, put `setarch -R` before the `cmake` and `ctest` commands.

The presets find the newest installed Qt and its matching compiler automatically. If Qt is not in a default location (`C:/Qt` to `F:/Qt`, or `~/Qt`), set the `QT_ROOT` environment variable to the Qt folder. In VSCode, choose a preset with `CMake: Select Configure Preset`.

`build/debug` and `build/release` do not include the Qt DLLs, so start them from VSCode. To run the app by double-clicking, use `build/dist`.

On ARM64, use the same presets. Linux needs the Qt ARM64 kit. Windows needs the MSVC ARM64 kit of Qt, LLVM (`clang++` on PATH) and the C++ tools of Visual Studio.

Every pull request is built on Windows and, with `linux-asan`, on Linux (`.github/workflows/check.yml`). The tests are not in the repository, so this only builds and starts the app. The fuzzers also run for a short time.

### Fuzzing

The programs in `Fuzz/Targets` give made-up data to the decoders and to the formats zip, 7z, rar, alz, egg and NTFS, many thousands of times, and stop at the first crash, wrong memory access or endless loop. They need Clang and Linux. The package `ntfs-3g` is only for the first input of the NTFS fuzzer.

`fuzz.yml` runs each one for 20 minutes every night, and keeps the crashes as an artifact.

| Command | Result |
|---|---|
| `cmake --workflow --preset linux-fuzz` | Builds the fuzzers |
| `ctest --preset linux-fuzz` | Runs each one for 20 seconds |
| `Fuzz/Run.sh NInflateFuzz 3600` | Runs one for an hour, and goes on where the last run stopped |
| `Fuzz/Run.sh NInflateFuzz build/crashes/<file>` | Runs a crash again |
| `Fuzz/Keep.sh NInflateFuzz build/crashes/<file> <name>` | Makes a crash as small as possible and keeps it in `Fuzz/Regressions` |

`ctest --preset linux-fuzz` also runs everything in `Fuzz/Regressions`, so an error that was fixed cannot come back unnoticed.

A push to `main` builds the app for every system (`.github/workflows/build.yml`). A tag such as `v0.1.0-alpha` also publishes the files in Releases with the text of `.github/RELEASE_NOTES.md`.

To edit the UI, open `Design/*.ui` in Qt Designer (`6.12.1/mingw_64/bin/designer.exe` in the Qt folder).

## Folders

```
CMake/             Toolchain file that finds Qt and its compiler
Design/            Qt Designer screens (appearance only)
Licenses/          Licenses of third-party code
Res/               Icons, strings for each language, style sheet, data tables
Src/
  main.cpp         Entry point
  App/             Service wiring (NApplication)
  Ui/              Windows and models
  Worker/          The separate process that reads archives
  Core/
    Archive/       Job runner, extraction to disk, list of formats
    Format/        One reader for each archive format, and the writers (a folder for each kind of file)
    Compress/      Compression methods (a folder for each family)
    Decompress/    Decompression methods (a folder for each family)
  Crypto/          Encryption and passwords
  Stream/          Byte sources and sinks, file access, checksums
  Manager/         App-wide shared services (string table)
  Util/            Data paths, common helpers
  System/          App-wide constants (name, version) and settings
```

The innermost folders under `Src/` are split into `Inc` (headers) and `Src` (sources). See [AGENTS.md](../AGENTS.md) (in Korean) for the detailed working rules.

## Data

Settings are stored in `%APPDATA%/NoAdZip`. Set the `NOADZIP_HOME` environment variable to use a different folder.
