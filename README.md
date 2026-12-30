# NoAdZip

**English** | [한국어](Docs/README.ko.md)

No Ads. No Fees. Just Compression.

A desktop archive program built with Qt Widgets. All compression methods are implemented in this repository, without external libraries.

> Work in progress: the app opens and extracts archives. The code for creating archives is ready, but there is no button for it yet.

## Formats

| | Open and extract |
|---|---|
| Common | zip (also zipx, jar, apk, docx and so on), 7z, rar (RAR 2 to 7), tar, iso |
| Korean | alz, egg |
| Single stream, or with tar | gz, bz2, xz, lzma, lz, zst, lz4, lzo, br, Z |
| Windows | cab, msu, msi, msp, wim, esd, swm, chm |
| Linux and macOS | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip |
| Disk images | iso, udf, FAT images (img, ima, vfd, st) |
| Older | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx (Amiga), uue |

Also supported: self-extracting archives (zip, 7z, rar and others), split archives, and passwords (AES and ZipCrypto in zip, 7z, rar, alz, egg, ace, arj, arc).

| | Create (code only for now) |
|---|---|
| With folders | zip, 7z (both with AES-256), tar, tar.gz, tar.bz2, tar.xz, tar.zst, tar.lz4, tar.lz |
| Single file | gz, bz2, xz, zst, lz4, lz |

Not supported: compression from RAR 1.5 and encryption from RAR 2, strong encryption of PKZIP, Quantum in cab, compressed files inside iso (zisofs), macOS disk images (dmg), and virtual disks. RAR archives cannot be created, because the license of RAR does not allow it.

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

The debug presets also build the tests. Run them with `ctest --preset debug`.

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
  Core/            Job runner, extraction to disk, list of formats
  Format/          One reader for each archive format, and the writers
  Compress/        Compression methods
  Decompress/      Decompression methods
  Crypto/          Encryption and passwords
  Stream/          Byte sources and sinks, file access, checksums
  Manager/         App-wide shared services (string table)
  Util/            Data paths, common helpers
  System/          App-wide constants (name, version) and settings
Tests/             Tests and sample archives
```

Each folder under `Src/` is split into `Inc` (headers) and `Src` (sources). See [AGENTS.md](AGENTS.md) (in Korean) for the detailed working rules.

## Data

Settings are stored in `%APPDATA%/NoAdZip`. Set the `NOADZIP_HOME` environment variable to use a different folder.
