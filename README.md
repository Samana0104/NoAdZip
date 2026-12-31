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
| Windows | cab, msu, msi, msp, wim, esd, swm, chm, setup programs made with NSIS (exe) |
| Linux and macOS | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip, dmg |
| Disk images | iso, udf, FAT images (img, ima, vfd, st) |
| Apps and firmware | Electron ASAR, Intel HEX (hex, ihex, ihx) |
| File systems | ext2, ext3, ext4, CramFS, NTFS, HFS+, APFS |
| Backup | zpaq |
| Partitions | MBR, GPT, WIC images using these partition tables |
| Virtual disks | Android Sparse, VHD, VDI, QCOW2, VMDK |
| Older | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx (Amiga), uue |

Also supported: self-extracting archives (zip, 7z, rar and others), split archives, and passwords (AES and ZipCrypto in zip, 7z, rar, alz, egg, ace, arj, arc, dmg, APFS, zpaq).

| | Create (code only for now) |
|---|---|
| With folders | zip, zipx, 7z, egg (all with AES-256), alz (with ZipCrypto), iso, wim, tar, tar.gz, tar.bz2, tar.xz, tar.zst, tar.lz4, tar.lz |
| Single file | gz, bz2, xz, zst, lz4, lz |

Not supported: compression from RAR 1.5 and encryption from RAR 2, strong encryption of PKZIP, and encrypted dmg files from before macOS 10.5. RAR archives cannot be created, because the license of RAR does not allow it.

Limits when creating: iso and wim have no password, because the formats do not know any. The password of alz is weak, because the format has only ZipCrypto. iso images keep full names, but programs that only read the Joliet names, such as Windows Explorer and 7-Zip, show the first 103 characters. Names in alz files must exist in the Korean code page (CP949).

### Image and package reader limits

- NTFS reads compressed, sparse and CompactOS files, but not encrypted ones (EFS). APFS reads encrypted volumes with the password of the volume or of a user, and sealed system volumes, but not Fusion drives, whose data is on two disks. A volume can also be inside a dmg.
- Setup programs made with NSIS show the files they install. The uninstaller is put together in the same way as the setup program does it. Names that depend on a variable keep it, such as `$TEMP`.
- zpaq shows the newest version of each file. Drive letters and leading slashes are removed from the paths.
- ASAR extracts embedded files and checks SHA-256 when present. Links and external .unpacked files are skipped and reported.
- Intel HEX produces one .bin per contiguous range, named by its starting address. Overlapping records are rejected. Decoded data is limited to 64 MiB.
- EXT supports clean volumes with direct and indirect blocks or extents. Journal replay, encryption, inline data and bigalloc are unsupported. CramFS supports little-endian images with 4 KiB pages and standard block pointers.
- Images with partitions (MBR with logical partitions, GPT, 512-byte sectors) show the files of each partition in partition-N. A partition with an unknown file system comes out as partition-N.img.
- Virtual disks and Android Sparse v1 show the files inside. If the file system is unknown, they produce one .raw file, which needs free space for the full virtual disk. Supported layouts include fixed and dynamic VHD, VDI 1.1, QCOW2 v2/v3 and monolithicSparse VMDK. No backing files, encryption, compressed clusters or VHDX. The size limit is 2 TiB with additional block and fragmentation limits.

## Build

You need Qt 6.12 (Widgets), CMake 3.25 or later, and Ninja. On Windows, install the MinGW 64-bit kit of Qt.

| Command | Result |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`, ready to run on PCs without Qt |

On Linux and macOS, add a prefix to the preset name: `linux-debug`, `linux-dist`, `macos-release`, and so on. Linux was tested on Ubuntu 24.04 (all tests pass), macOS not yet. `clang-debug` builds with Clang on Windows.

The presets find the newest installed Qt and its matching compiler automatically. If Qt is not in a default location (`C:/Qt` to `F:/Qt`, or `~/Qt`), set the `QT_ROOT` environment variable to the Qt folder. In VSCode, choose a preset with `CMake: Select Configure Preset`.

`build/debug` and `build/release` do not include the Qt DLLs, so start them from VSCode. To run the app by double-clicking, use `build/dist`.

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
    Format/        One reader for each archive format, and the writers
    Compress/      Compression methods
    Decompress/    Decompression methods
  Crypto/          Encryption and passwords
  Stream/          Byte sources and sinks, file access, checksums
  Manager/         App-wide shared services (string table)
  Util/            Data paths, common helpers
  System/          App-wide constants (name, version) and settings
```

Each folder under `Src/`, and each of the three inside `Core/`, is split into `Inc` (headers) and `Src` (sources). See [AGENTS.md](AGENTS.md) (in Korean) for the detailed working rules.

## Data

Settings are stored in `%APPDATA%/NoAdZip`. Set the `NOADZIP_HOME` environment variable to use a different folder.

## License

NoAdZip is under the [MIT License](LICENSE). Anyone, including companies, may use, change and share it for free. There is no warranty.

Qt (LGPL 3) and other third-party code keep their own licenses. The Quantum decoder of cab files is under LGPL 2.1. If you share NoAdZip, include the `Licenses` folder. See [THIRD_PARTY_NOTICES.txt](Licenses/THIRD_PARTY_NOTICES.txt).
