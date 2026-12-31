# Formats

**English** | [한국어](FORMATS.ko.md) | [Back to README](../README.md)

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
| Databases | SQLite (db, db3, sqlite, sqlite3) |
| Documents | hwp, hwpx, doc, xls, ppt (also dot, xlt, pps, pot), docx, xlsx, pptx, rtf |
| 3D models | glb, gltf, vrm, drc, fbx, blend, usd, usda, usdc, usdz, dae, zae, 3ds, prj, stl, ply, 3mf, 3dm, vox, pmx, pmd, lwo, lxo, x, ms3d, md5mesh, mdl (Quake, Half-Life), md2, md3, abc, off, amf, x3d, x3dv, wrl (VRML 2), ac, ase, b3d, smd, iqm, dxf, mesh.xml (Ogre), irrmesh, ogex, max |
| Music | flac, m4a, m4b, m4r (ALAC, FLAC), ape, wv, tta, shn, ogg, oga (FLAC), caf, wav, w64, aiff, au, dsf, dff |
| Images of albums | cue (with bin, wav, flac, ape and others), nrg, ccd/img, mds/mdf, cdi, toc (cdrdao), iso of SACDs |
| Music, only covers and tags | mp3, aac, mpc, wma, tak, ofr, opus, spx, ogg (Vorbis), m4a (AAC) |
| Programs | Windows PE (exe, dll, sys, ocx, scr and others), Linux ELF (so, ko, o, files without an extension), macOS Mach-O (dylib, bundle, universal files) |
| Partitions | MBR, GPT, WIC images using these partition tables |
| Virtual disks | Android Sparse, VHD, VDI, QCOW2, VMDK |
| PC games | pak (Quake, Unreal Engine), wad (Doom, Quake, Half-Life), pk3, vpk, gma, bsa, ba2, mpq (also w3x, scx and so on), Unity (assets, bundle, unity3d), pck (Godot), rpa (Ren'Py), xp3 (KiriKiri), rgssad, rgss2a, rgss3a (RPG Maker) |
| Consoles | nds, dsi, narc, 3ds (cci), cia, cxi, 3dsx, GameCube (gcm, iso, rvz, wia, gcz, ciso), PlayStation and Dreamcast (bin/cue, gdi, chd), PSP (cso, zso, pbp), Xbox and Xbox 360 (xiso) |
| Older | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx (Amiga), uue |

Also supported: self-extracting archives (zip, 7z, rar and others), split archives, and passwords (AES and ZipCrypto in zip, 7z, rar, alz, egg, ace, arj, arc, dmg, APFS, zpaq, pak of Unreal Engine, documents of Word, Excel and PowerPoint).

| | Create (code only for now) |
|---|---|
| With folders | zip, zipx, 7z, egg (all with AES-256), alz (with ZipCrypto), iso, wim, tar, tar.gz, tar.bz2, tar.xz, tar.zst, tar.lz4, tar.lz |
| Single file | gz, bz2, xz, zst, lz4, lz |

Not supported: compression from RAR 1.5 and encryption from RAR 2, strong encryption of PKZIP, and encrypted dmg files from before macOS 10.5. RAR archives cannot be created, because the license of RAR does not allow it.

Limits when creating: iso and wim have no password, because the formats do not know any. The password of alz is weak, because the format has only ZipCrypto. iso images keep full names, but programs that only read the Joliet names, such as Windows Explorer and 7-Zip, show the first 103 characters. Names in alz files must exist in the Korean code page (CP949).

## Image and package reader limits

- NTFS reads compressed, sparse and CompactOS files, but not encrypted ones (EFS). APFS reads encrypted volumes with the password of the volume or of a user, and sealed system volumes, but not Fusion drives, whose data is on two disks. A volume can also be inside a dmg.
- Setup programs made with NSIS show the files they install. The uninstaller is put together in the same way as the setup program does it. Names that depend on a variable keep it, such as `$TEMP`.
- zpaq shows the newest version of each file. Drive letters and leading slashes are removed from the paths.
- ASAR extracts embedded files and checks SHA-256 when present. Links and external .unpacked files are skipped and reported.
- Intel HEX produces one .bin per contiguous range, named by its starting address. Overlapping records are rejected. Decoded data is limited to 64 MiB.
- SQLite databases give one CSV file for each table, and schema.sql with the structure: tables, relations (foreign keys), indexes, views and triggers. The CSV files are UTF-8 with a BOM, so that Excel opens them correctly. NULL is an empty cell, an empty text is `""`, and a BLOB is `X'hexadecimal'`. Changes in a `-wal` file next to the database are included. VIRTUAL generated columns and virtual tables are left out of the CSV files, and an unfinished `-journal` file is not rolled back. Encrypted databases (SQLCipher) cannot be opened.
- A program that holds an archive (self-extracting files, NSIS, AppImage) shows the files of that archive. Any other program is taken apart itself.
  - Windows: the resources folder has icons and cursors (ico, cur), bitmaps (bmp), strings and version information (txt) and the manifest (xml). Other resources, such as dialogs and menus, are written as they are stored. The sections folder has the sections. The signature and data appended to the file are separate files.
  - Linux and macOS: each section becomes a file. Compressed debug sections are decompressed. A universal file has one folder for each processor.
  - Code stays machine code and is not turned back into source. The original contents of programs packed with UPX, .NET managed resources and the contents of Inno Setup installers are not extracted.
- Documents give their text, pictures and attached files. Fonts, the look of tables and the layout of pages are not restored.
  - The text of hwp, doc and rtf is in document.txt. Headers and comments of doc and rtf, and footnotes of doc, are separate txt files. A ppt has one txt for each slide, and one for its notes. An xls has one CSV file for each sheet, where formulas have the last value that was calculated.
  - Pictures are in the folder images, documents and files inside the document in attachments, the source of macros in macros, and sounds in sounds. The original parts of the file are in the folder streams.
  - docx, xlsx, pptx and hwpx are zip files, so the files inside are shown as they are. If there are macros, their source is added in the folder macros.
  - An hwp with a password cannot be opened. An hwp for distribution only gives the preview text and the pictures. For doc, xls and ppt, passwords work with RC4, but not with the older XOR method.
  - Addresses of links and the numbers of lists are not part of the text. An empty cell in a table of a doc can split its row. Word 2, Excel 4, PowerPoint 95 and anything older, and hwp 3.0 are unsupported.
- 3D models become one OBJ file for each object in the meshes folder, with the colors and textures in materials.mtl. Textures and preview pictures in the file come out as they are. Packed shapes (Draco, meshopt) are unpacked too.
  - Bones and movements are left out. Objects are where the file puts them. Only mdl, md2 and md3 of Quake give one OBJ for each step of a movement.
  - blend (2.4 to 5.0): also gives pictures, sounds, fonts and texts. The results of modifiers that were not applied, and the colors of points, are left out.
  - 3mf, usdz and zae are zip files, so the files inside are shown as they are, plus a meshes folder. The same goes for kmz and packed amf. Other usd files that a usd file points to, and basic shapes such as cubes and spheres, are read too, but not PointInstancer or files inside another usdz.
  - abc (Alembic) gives the shapes of the first moment only. Older files based on HDF5 cannot be read.
  - dxf gives the faces and lines of text files only. Binary dxf, curved surfaces and VRML 1 are not supported.
  - 3dm (Rhino) gives the stored meshes only. Curved surfaces are not converted. max (3ds Max) gives the streams inside as they are.
  - c4d, skp, dwg and mdl of the Source engine are not supported.
- Music that was packed without loss becomes wav files. If the file has a checksum, the sound is checked with it. DSD (dsf, dff, SACD) becomes dsf files.
  - If there is a cue inside the file, or one with the same name next to it, each track is a file. The pause before a track is at the end of the track before it.
  - Covers are picture files such as cover.jpg, titles and artists are in tags.txt, and the words of a song are in lyrics.txt or an lrc file. The cue of an album with several files gives all tracks at once.
  - Methods that drop a part of the sound, such as mp3, aac, Vorbis and Opus, are not decoded, and neither are TAK and OptimFROG. These files give their covers and tags only. MPEG-4 ALS and MLP (TrueHD) are not supported.
  - Lossy wv files are unpacked without their correction file (wvc). ape works from version 3.80. A tta with a password needs that password.
- Game files give the files inside as they are. Code stays machine code and is not turned back into source.
  - Unity: items with a name are in a folder for each kind. Textures become png, dds, ktx, astc or crn, in the compression they are stored in. Unity stores them upside down, so textures other than png may look flipped. Sounds keep their format, such as fsb, and items without a common format, such as meshes, are .dat files. The original files are in the files folder.
  - Unreal Engine: enter the AES key (Base64 or hexadecimal) as the password. Files compressed with Oodle and the newer containers (utoc, ucas) cannot be extracted.
  - mpq: without a file list, numbers are used as names, and some encrypted files that need their name cannot be extracted. Patch files are unsupported.
  - Nintendo DS and 3DS: narc, LZ10 and LZ11 files inside are unpacked too. Encrypted 3DS files and Wii discs are not extracted, because they need the keys of the console. The same goes for encrypted Godot pck and PSP pbp files.
  - CDs: if the list of the tracks (cue, gdi, ccd, mds) is next to a bin, img or mdf, opening that file also gives the separate tracks. Music tracks become wav files, with their titles as names if the image has them (CD-TEXT). The pause before a track is left out. Encrypted mdx files are not supported. XA sound and video files of the PlayStation come out as whole sectors of 2352 bytes.
  - Only version 5 of chd is supported, without parent files.
- EXT supports volumes with direct and indirect blocks or extents. If a volume was not shut down cleanly, the changes in its journal are included, and the file itself stays as it is. Encryption, inline data, bigalloc and fast commit journals are unsupported. CramFS supports little-endian images with 4 KiB pages and standard block pointers.
- Images with partitions (MBR with logical partitions, GPT, 512-byte sectors) show the files of each partition in partition-N. A partition with an unknown file system comes out as partition-N.img.
- Virtual disks and Android Sparse v1 show the files inside. If the file system is unknown, they produce one .raw file, which needs free space for the full virtual disk. Supported layouts include fixed and dynamic VHD, VDI 1.1, QCOW2 v2/v3 and monolithicSparse VMDK. No backing files, encryption, compressed clusters or VHDX. The size limit is 2 TiB with additional block and fragmentation limits.
