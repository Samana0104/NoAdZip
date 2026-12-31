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

<p align="center"><img src="Docs/Images/formats-en.svg" width="880" alt="Formats that NoAdZip can open, such as zip, 7z, rar, tar, iso, alz, egg, exe, SQLite, 3D models, music albums and game files. The full list is in Docs/FORMATS.md."></p>

It also takes apart programs (exe, dll, ELF, Mach-O) into icons, texts and sections, and turns SQLite databases into CSV files. It also opens the files of games and engines, such as Unity, Unreal Engine, Godot, Nintendo DS and GameCube. From documents (hwp, doc, xls, ppt, rtf) it takes the text, pictures, sheets and macros. 3D models (glTF, FBX, Blender, USD, STL and more) become OBJ files with their textures. Music without loss (FLAC, ALAC, APE, WavPack and more) and images of albums (cue, nrg, SACD) become one file for each track, with covers and tags.

All compression methods are implemented in this repository, without external libraries. See [FORMATS.md](Docs/FORMATS.md) for details and limits.

## Build

```powershell
cmake --workflow --preset dist
```

You need Qt 6.12, CMake 3.25 or later, and Ninja. The app is in `build/dist`. See [BUILD.md](Docs/BUILD.md) for Linux, macOS and development.

## License

[MIT](LICENSE). Qt and other third-party code [keep their own licenses](Licenses/THIRD_PARTY_NOTICES.txt), and the Quantum decoder of cab files is under LGPL 2.1. If you share NoAdZip, include the `Licenses` folder.
