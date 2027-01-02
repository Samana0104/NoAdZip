<p align="center"><img src="Res/Icons/app.svg" width="96" alt=""></p>
<h1 align="center">NoAdZip</h1>
<p align="center">No Ads. No Fees. Just Compression.</p>
<p align="center"><b>English</b> | <a href="Docs/README.ko.md">한국어</a></p>

<p align="center"><img src="Docs/Images/window-en.png" width="660" alt="The NoAdZip window with the files of a 7z archive"></p>

NoAdZip is not a commercial product. It is completely free for everyone, at home or at work, and you do not need to ask.

> Work in progress: the app opens and extracts archives. The code for creating archives is ready, but there is no button for it yet.

## Download

Get the alpha from [Releases](https://github.com/Samana0104/NoAdZip/releases): Windows, macOS and Ubuntu, for x64 and ARM64.

## Formats

<p align="center"><picture>
  <source media="(prefers-color-scheme: dark)" srcset="Docs/Images/formats-en-dark.svg">
  <img src="Docs/Images/formats-en.svg" width="840" alt="Extract and create: archives such as zip, 7z, tar, alz and egg, installers, disk images, virtual disks, file systems, documents, data, 3D models, video, music, CDs, games and old formats. Extract only: rar, covers and tags of some music, programs, Outlook data files, setup programs, msp and xip, BitLocker disks and some game files. The full list is in Docs/FORMATS.md.">
</picture></p>

If a format has several extensions, the picture only has the best known ones. All extensions and limits are in [FORMATS.md](Docs/FORMATS.md).

- **Extract**: it also takes apart files that are not archives. 3D models become OBJ files with textures, SQLite becomes CSV, albums become one file for each track, videos become separate video, sound and subtitle tracks, mailboxes become mails, and programs become icons and sections.
- **Create**: the other way round, it puts files together into one. Images become a video, for example. Videos are not converted to another codec. So far this is only in the code, without a button in the app.

All compression methods are implemented in this repository, without external libraries.

Encrypted files of a game or a console need its key. The app contains none. [FORMATS.md](Docs/FORMATS.md#keys-of-games) tells how to add your own.

## Build

```powershell
cmake --workflow --preset dist
```

You need Qt 6.12, CMake 3.25 or later, and Ninja. The app is in `build/dist`. See [BUILD.md](Docs/BUILD.md) for Linux, macOS and development.

## License

[MIT](LICENSE). Qt and other third-party code [keep their own licenses](Licenses/THIRD_PARTY_NOTICES.txt), and the Quantum decoder of cab files is under LGPL 2.1. If you share NoAdZip, include the `Licenses` folder.
