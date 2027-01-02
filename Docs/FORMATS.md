# Formats

**English** | [한국어](FORMATS.ko.md) | [Back to README](../README.md)

| | Open and extract |
|---|---|
| Common | zip (also zipx, jar, apk, docx and so on), 7z, rar (RAR 2 to 7), tar, iso |
| Korean | alz, egg |
| Single stream, or with tar | gz, bz2, xz, lzma, lz, zst, lz4, lzo, br, Z, lzfse, sz (Snappy), pbzx |
| One file with a password | AES Crypt (aes), OpenPGP (gpg, pgp, asc) |
| Windows | cab, msu, msi, msp, wim, esd, swm, chm, setup programs (NSIS, Inno Setup, InstallShield, WiX) |
| Linux and macOS | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip, dmg, Apple Archive (aar, yaa) |
| Disk images | iso, udf, isz (UltraISO), FAT images (img, ima, vfd, st), DiskCopy (dc42, image), msa of the Atari, dms of the Amiga |
| Encrypted disks | BitLocker, LUKS 1 and 2, VeraCrypt and TrueCrypt (hc, tc) |
| Android | super.img, payload.bin (updates), boot.img |
| Apps and firmware | Electron ASAR, Intel HEX (hex, ihex, ihx), UEFI firmware (fd, fv, cap, rom), pak of Chromium, dat of ICU |
| File systems | ext2, ext3, ext4, XFS, Btrfs, ZFS, F2FS, UFS, EROFS, CramFS, JFFS2, UBIFS (also in UBI), NTFS, ReFS, exFAT, HFS, HFS+, MFS, APFS, Amiga (adf, hdf), Commodore (d64, d71, d81) |
| Backup | zpaq |
| Databases | SQLite (db, db3, sqlite, sqlite3) |
| Documents | hwp, hwpx, doc, xls, ppt (also dot, xlt, pps, pot), docx, xlsx, pptx, rtf, pdf |
| Books and fonts | Kindle (mobi, azw, azw3, prc), Palm (pdb), woff, woff2 |
| Mail | eml, emlx, mht, mhtml, mbox, Outlook (msg, oft, pst, ost), winmail.dat (tnef) |
| 3D models | glb, gltf, vrm, drc, fbx, blend, usd, usda, usdc, usdz, dae, zae, 3ds, prj, stl, ply, 3mf, 3dm, vox, pmx, pmd, lwo, lxo, x, ms3d, md5mesh, mdl (Quake, Half-Life), md2, md3, abc, off, amf, x3d, x3dv, wrl (VRML 2), ac, ase, b3d, smd, iqm, dxf, mesh.xml (Ogre), irrmesh, ogex, max |
| Video containers | avi, mp4, mov, qt, m4v, 3gp, 3g2, f4v, mkv, webm, mk3d, ts, mts, m2ts, m2t, mpg, mpeg, vob, mod, ps, flv, ogv, ogm, wmv, asf, mxf, ivf, Flash (swf) |
| Video streams | h264, 264, avc, h265, 265, hevc, h266, 266, vvc, m1v, m2v, mpv, m4v, obu, av1 |
| Music | mp3, mp2, mp1, aac, m4a, m4b, m4r (AAC, ALAC, FLAC), ogg, oga (Vorbis, FLAC), opus, flac, ape, wv, tta, shn, caf, wav, w64, aiff, au, dsf, dff, sounds of games (wem, hca, adx) |
| Images of albums | cue (with bin, wav, flac, ape and others), nrg, ccd/img, mds/mdf, cdi, toc (cdrdao), iso of SACDs |
| Music, only covers and tags | mpc, wma, tak, ofr, spx |
| Programs | Windows PE (exe, dll, sys, ocx, scr and others), Linux ELF (so, ko, o, files without an extension), macOS Mach-O (dylib, bundle, universal files), .NET programs in one file, programs made with PyInstaller |
| Partitions | MBR, GPT, RDB of the Amiga, LVM 2 and RAID 1 of Linux, WIC images |
| Virtual disks | Android Sparse, VHD, VHDX, VDI, QCOW, QCOW2, VMDK |
| PC games | Unreal Engine (pak, utoc, ucas), pak (Quake), wad (Doom, Quake, Half-Life), pk3, vpk, gma, bsa, ba2, mpq (also w3x, scx and so on), Unity (assets, bundle, unity3d), pck (Godot), rpa (Ren'Py), xp3 (KiriKiri), rgssad, rgss2a, rgss3a (RPG Maker), GameMaker (win, unx, dat), id Tech (resources, pack, streamdb), Ragnarok Online (grf, gpf), big of EA, package (The Sims, Spore, Jai), spc (Danganronpa V3) |
| Sounds and packs of game tools | Wwise (bnk, pck), FMOD (fsb, bank, resource), CRI (cpk, awb, acb) |
| Consoles | nds, dsi, narc, 3ds (cci), cia, cxi, 3dsx, GameCube and Wii (gcm, iso, rvz, wia, gcz, ciso, wbfs), Switch (nsp, xci, pfs0, hfs0), PlayStation and Dreamcast (bin/cue, gdi, chd), PSP (cso, zso, pbp), PlayStation 3 and 4 (psarc), PS Vita (vpk), param.sfo, Xbox and Xbox 360 (xiso) |
| Older | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx (Amiga), StuffIt (sit, sea), Compact Pro (cpt), BinHex (hqx), MacBinary, uue, xxe, b64, yenc |

Also supported: self-extracting archives (zip, 7z, rar and others), split archives, and passwords (AES and ZipCrypto in zip, 7z, rar, alz, egg, ace, arj, arc, dmg, APFS, zpaq, pdf, Inno Setup, AES Crypt, OpenPGP, FMOD, documents of Word, Excel and PowerPoint, encrypted disks).

Not supported: compression from RAR 1.5 and encryption from RAR 2, strong encryption of PKZIP, and encrypted dmg files from before macOS 10.5.

### Keys of games

Encrypted files of a game only open with the key of that game. The app contains no keys. Type a key that you have where the password goes, or make a file `keys.txt` in the data folder of the app, with one `name=key` on each line. Keys are written in hexadecimal digits or Base64. The data folder is `%APPDATA%\NoAdZip` on Windows, `~/.local/share/NoAdZip` on Linux, and `~/Library/Application Support/NoAdZip` on macOS.

| File | Name |
|---|---|
| pak and utoc of Unreal Engine | `unreal` |
| pck of Godot | `godot` |
| psarc | `psarc` |
| Wii discs | `wii-common`, and `wii-common-1` for Korean ones |
| Sounds of CRI (hca, awb) | `cri` |
| 3DS | The names that the console uses (`slot0x2CKeyX`, `common0`, and so on) |

A name can come several times. The app tries all of its keys. From nsp and xci of the Switch, only the package is opened, and the encrypted files in it come out as they are.

### Left out on purpose

- Only their makers know the structure, or there were no samples to check with: Bink 2, wz of MapleStory, sar and nsa of NScripter, FreeArc, DAA, pea, lrz, PMA
- Old computers with little to find: images of the Apple II and of Commodore tapes (t64), rare archives from DOS in the 1990s
- Unpacking them would make them useless: packs of git, flatpak (OSTree)
- The original contents of programs that were packed with UPX or made with Nuitka
- FileVault 2 (CoreStorage) and aea from Apple

## Creating (only in the code so far)

The extension decides the format. Each format has places for files, and files find their places by their names. Many formats can be made again from the folder of an unpacked one.

| | What can be made |
|---|---|
| Common | zip, zipx, 7z, egg, alz, tar (also with the single files below), zpaq |
| Single files | gz, bz2, xz, zst, lz4, lz, lzma, z, br, lzo, lzfse, sz (Snappy), pbzx |
| One file with a password | aes (AES Crypt), gpg |
| Based on zip | jar, war, ear, apk, aar, ipa, xpi, crx, nupkg, whl, vsix, appx, msix, the docx, xlsx, and pptx families, odt, ods, odp, odg, hwpx, epub, cbz, kmz, pk3, pk4, xps |
| Windows | cab, msu, msi, chm, wim, swm, esd, lib |
| Linux and macOS | deb, rpm, cpio, ar, a, squashfs, snap, AppImage, CramFS, xar, pkg, dmg, yaa |
| Disks and file systems | iso, udf, FAT images (img, ima, vfd, st), ext2 (also mounts as ext3 and ext4), XFS, Btrfs, ZFS, F2FS, UFS, EROFS, JFFS2, UBIFS, UBI, exFAT, HFSX, MFS, NTFS, APFS, adf, hdf, d64, d71, d81, MBR, GPT, wic, VHD, VHDX, VDI, QCOW2, VMDK, Android Sparse, super, boot, dc42, msa, dms |
| Encrypted disks | VeraCrypt (hc), LUKS 1 (luks) |
| Documents and data | doc, xls, ppt, hwp, max (from the folder "streams" of an unpacked one), rtf (texts and pictures), SQLite (from CSV), Electron ASAR, Intel HEX, UEFI firmware (fd, fv, cap), uue, xxe, b64, yenc, pdf (one picture on each page), mobi, eml, mht, mbox, woff, woff2 |
| 3D models (from OBJ and textures) | glb, gltf, vrm, drc, fbx, blend, usd, usda, usdc, usdz, abc, dae, zae, 3ds, prj, stl, ply, 3mf, amf, 3dm, vox, pmx, pmd, lwo, lxo, x, ms3d, md5mesh, mdl, md2, md3, off, x3d, x3dv, wrl, ac, ase, b3d, smd, iqm, dxf, mesh, mesh.xml, irrmesh, ogex |
| Video | Restore the formats above from their parts. Create avi, mp4, mov, qt, m4v or mkv from images, and mkv or webm from VP8 or VP9 IVF. |
| Music | mp3, aac, m4a, m4b, m4r (AAC, ALAC), ogg, oga (Vorbis), opus, flac, ape, wv, tta, shn, wav, rf64, w64, aiff, aifc, au, caf, dsf, dff, adx, wem |
| Disc images | cue, toc, nrg, ccd, mds, cdi, gdi, chd |
| PC games | pak (Quake, Unreal Engine), wad, vpk, gma, bsa, ba2, mpq (w3x, scx, and others), pck, rpa, rgssad, rgss2a, rgss3a, xp3, Unity (assets, bundle, unity3d), grf, gpf, big, package, spc, dat of GameMaker and ICU, pak of Chromium, cpk, awb, fsb, bnk |
| Consoles | nds, dsi, narc, cci, cia, cxi, cfa, 3dsx, nsp, gcm, wbfs, rvz, wia, gcz, ciso, cso, zso, pbp, psarc, vpk for the PS Vita, param.sfo (from CSV), xiso |
| Old formats | lzh, arj, zoo, arc, ark, sq, ace, sqz, lzx (Amiga), sit, cpt, hqx, macbin |

Passwords work for zip, zipx, 7z, egg, zpaq, aes, gpg, hc, luks (AES-256), and alz (ZipCrypto). aes, gpg, hc, and luks always need one.

What cannot be made yet:

- These need new compression code: wma, mpc, tak, ofr, hca
- These only store files without packing them: ace, sqz, lzx (Amiga). cab and msi are packed only with MSZIP, and esd with LZX like wim, not with LZMS.
- These are impossible: rar (its license forbids it), xip (needs a signature from Apple), xci (needs a signature from Nintendo), and azw3 (only Amazon makes it)
- These make no sense: programs (exe, dll, ELF, Mach-O) come from compilers. An msp is the difference between two installers, so there are no files to put in. Setup programs of Inno Setup, InstallShield, and WiX, and the programs of .NET and PyInstaller need the code of those tools.
- Programs keep their own data in these, so nobody makes them by hand: pst, ost, winmail.dat, payload.bin, swf, utoc, packs of id Tech, bank of FMOD, acb of CRI
- These can only be read, because a mistake could cost data: BitLocker, LVM, RAID, and old HFS (HFSX can be made instead)
- ReFS can only be read. Its structure is not public, and there is no way to check whether a new one is right.

Limits:

- iso, wim, and disk images other than hc and luks cannot have a password. alz passwords are weak because the format only has ZipCrypto.
- iso keeps full names, but programs that read only the Joliet names, such as Windows Explorer and 7-Zip, show the first 103 characters. alz can only hold names with letters that exist in CP949.
- Formats without folders (ar, lib, arc, uue) keep only the names of the files. Symbolic links only go into formats that have a place for them.
- Each crx is signed with a new key. Its extension ID therefore changes every time, and can never be the one of an extension in the Chrome Web Store. A manifest.json is required.
- An msi copies its files to a folder of the user. It does not add registry entries, services, or shortcuts. Packages (msi, appx, msix, apk, rpm, pkg, and others) are not signed. Systems that ask for a signature only install them after you sign them.
- 3D models have no skeletons or animations. Some formats lose colors or textures, or get the nearest ones they have. vox turns the shape into cubes.
- vrm takes a glb with a human skeleton and finds the bones by their names (Mixamo, VRoid, Blender, Unreal, MMD). From OBJ files it makes a simple new skeleton.
- Disc images take songs in CD quality (44.1 kHz, 16 bits, stereo) and data tracks.
- Files for consoles are neither signed nor encrypted, so they do not run on consoles that are not modified.
- mdf and bin files are made together with mds and cue.
- br does not use the word list that is part of Brotli, so very short texts get a little larger than with other tools. woff2 leaves the shapes of the letters as they are, which makes it about 20 % larger.
- wem and fsb hold sounds without compression. Games play them in the same way.
- Formats of old Macs (sit, cpt, hqx, macbin, MFS) take the resources of a file from the file `._name` next to it (AppleDouble). Unpacking gives the same names.
- If an adf is too small (880 KB), make an hdf. There are no folders in d64, d71, d81, and MFS.
- Images of file systems are as large as their files need. With a disk size, the rest is free space. Btrfs, ZFS, UBIFS, JFFS2, and EROFS offer several ways to compress.
- JFFS2, UBIFS, and UBI only mount if the sizes of the erase blocks and pages are those of the flash memory.
- exFAT has no links. Names in one folder that differ only in upper and lower case are refused.
- UEFI firmware is made again from the folders of an unpacked one, or as a new volume from efi files. With volume.csv, everything keeps its order and place. The code that runs first is bound to its address, so it no longer starts if something before it changes its size. Signatures of the maker cannot be made again. Do not write such a file to a real mainboard without care.

## Image and package reader limits

- NTFS reads compressed, sparse and CompactOS files, but not encrypted ones (EFS). APFS reads encrypted volumes with the password of the volume or of a user, and sealed system volumes, but not Fusion drives, whose data is on two disks. A volume can also be inside a dmg.
- Setup programs made with NSIS show the files they install. The uninstaller is put together in the same way as the setup program does it. Names that depend on a variable keep it, such as `$TEMP`.
- Setup programs made with Inno Setup (4.0.10 to 7, also with a password), InstallShield (data1.cab, or all in one exe), and WiX show the files they install, too.
- BitLocker opens with its password or the recovery key of 48 digits, but not if its encryption is not finished, or if only a key file or the TPM opens it. LUKS and VeraCrypt work with AES only. A hidden volume of VeraCrypt opens with its own password. PIM and key files are not supported. The files in the disk are shown at once.
- Plain volumes of LVM 2 and one disk of a RAID 1 of Linux can be read, but not volumes that are spread over several disks, or other kinds of RAID.
- OpenPGP files open if they are locked with a password, or only signed. Files for a public key need the secret key and stay closed. Signatures are not checked.
- zpaq shows the newest version of each file. Drive letters and leading slashes are removed from the paths.
- ASAR extracts embedded files and checks SHA-256 when present. Links and external .unpacked files are skipped and reported.
- Intel HEX produces one .bin per contiguous range, named by its starting address. Overlapping records are rejected. Decoded data is limited to 64 MiB.
- SQLite databases give one CSV file for each table, and schema.sql with the structure: tables, relations (foreign keys), indexes, views and triggers. The CSV files are UTF-8 with a BOM, so that Excel opens them correctly. NULL is an empty cell, an empty text is `""`, and a BLOB is `X'hexadecimal'`. Changes in a `-wal` file next to the database are included. VIRTUAL generated columns and virtual tables are left out of the CSV files, and an unfinished `-journal` file is not rolled back. Encrypted databases (SQLCipher) cannot be opened.
- A program that holds an archive (self-extracting files, NSIS, AppImage) shows the files of that archive. Any other program is taken apart itself.
  - Windows: the resources folder has icons and cursors (ico, cur), bitmaps (bmp), strings and version information (txt) and the manifest (xml). Other resources, such as dialogs and menus, are written as they are stored. The sections folder has the sections. The signature and data appended to the file are separate files.
  - Linux and macOS: each section becomes a file. Compressed debug sections are decompressed. A universal file has one folder for each processor.
  - Code stays machine code and is not turned back into source. The original contents of programs packed with UPX and .NET managed resources are not extracted.
- Documents give their text, pictures and attached files. Fonts, the look of tables and the layout of pages are not restored.
  - The text of hwp, doc and rtf is in document.txt. Headers and comments of doc and rtf, and footnotes of doc, are separate txt files. A ppt has one txt for each slide, and one for its notes. An xls has one CSV file for each sheet, where formulas have the last value that was calculated.
  - Pictures are in the folder images, documents and files inside the document in attachments, the source of macros in macros, and sounds in sounds. The original parts of the file are in the folder streams.
  - docx, xlsx, pptx and hwpx are zip files, so the files inside are shown as they are. If there are macros, their source is added in the folder macros.
  - An hwp with a password cannot be opened. An hwp for distribution only gives the preview text and the pictures. For doc, xls and ppt, passwords work with RC4, but not with the older XOR method.
  - Addresses of links and the numbers of lists are not part of the text. An empty cell in a table of a doc can split its row. Word 2, Excel 4, PowerPoint 95 and anything older, and hwp 3.0 are unsupported.
  - A pdf gives the text of each page, and its pictures, fonts, and attached files. Scanned pages only give pictures. A pdf that is locked with a certificate cannot be opened.
- Mails are taken apart into text and attached files. From pst and ost, every mail becomes an eml in the folder where it was. Contacts and appointments become eml files too.
- Kindle books give their text (html), pictures, and fonts. The lock (DRM) of books from Amazon is not removed.
- 3D models become one OBJ file for each object in the meshes folder, with the colors and textures in materials.mtl. Textures and preview pictures in the file come out as they are. Packed shapes (Draco, meshopt) are unpacked too.
  - Bones and movements are left out. Objects are where the file puts them. Only mdl, md2 and md3 of Quake give one OBJ for each step of a movement.
  - blend (2.4 to 5.0): also gives pictures, sounds, fonts and texts. The results of modifiers that were not applied, and the colors of points, are left out.
  - 3mf, usdz and zae are zip files, so the files inside are shown as they are, plus a meshes folder. The same goes for kmz and packed amf. Other usd files that a usd file points to, and basic shapes such as cubes and spheres, are read too, but not PointInstancer or files inside another usdz.
  - abc (Alembic) gives the shapes of the first moment only. Older files based on HDF5 cannot be read.
  - dxf gives the faces and lines of text files only. Binary dxf, curved surfaces and VRML 1 are not supported.
  - 3dm (Rhino) gives the stored meshes only. Curved surfaces are not converted. max (3ds Max) gives the streams inside as they are.
  - c4d, skp, dwg and mdl of the Source engine are not supported.
- Video creation takes a folder of images or extracted video parts.
  - Use equally sized PNGs or three-channel baseline JPEGs. Use zero-padded numbers for ordering by name. The default is 30 fps. An optional fps.txt can specify a rate such as 25 or 30000/1001. Limits are one million frames and 4096 × 2160 pixels per frame.
  - AVI and MKV compress opaque PNGs (up to 8 bits per channel) losslessly as RGB24 with LCL ZLIB. JPEGs become Motion JPEG. MP4, MOV, QT and M4V store the PNG or JPEG frames unchanged. Player support varies. These image sequences extract back to images and fps.txt.
  - MKV and WebM also accept a single VP8 or VP9 IVF file. Newly created videos have no audio.
- **Extracting existing videos** depends on the format. Single-stream RGB24 and LCL ZLIB (no filtering or split blocks) AVI files extract to PNG. Motion JPEG AVI extracts to JPG.
  - Other videos split into tracks or packet groups. MP4, MOV and MKV tracks with four-byte lengths and AVC or HEVC configuration extract to Annex B (.h264 or .h265). Ogg streams become separate .ogg files. Transport streams split by PID and MPEG-PS by PES stream. Binary parts can contain compressed tracks, subtitles, attachments or container data. Some require the container for playback.
  - If the folder includes layout.nazv, keep all files together and save in the original format for byte-exact reconstruction. Names, sizes and ordering information are required. Transcoding and arbitrary track editing are unsupported.
  - Raw H.264, HEVC and VVC need start codes and sequence headers. AV1 needs sized OBUs starting with a temporal delimiter. These streams split into configuration and compressed data without pixel decoding. ASF supports fixed-length packets. Encrypted media is not decrypted.
  - A video that was cut off, by a stopped download or recording, counts as damaged. Only TS files may end inside a packet. Videos whose tracks are mixed in more than 4 million pieces, such as very long TS recordings, cannot be opened.
- Music becomes wav files. If the file has a checksum, the sound is checked with it. DSD (dsf, dff, SACD) becomes dsf files.
  - If there is a cue inside the file, or one with the same name next to it, each track is a file. The pause before a track is at the end of the track before it.
  - Covers are picture files such as cover.jpg, titles and artists are in tags.txt, and the words of a song are in lyrics.txt or an lrc file. The cue of an album with several files gives all tracks at once.
  - The sound of wma, Musepack, Speex, TAK and OptimFROG is not decoded. These files give their covers and tags only. AAC can be LC, Main or HE-AAC (also v2), and mp4 can also hold MP3. MPEG-4 ALS and MLP (TrueHD) are not supported.
  - When you create mp3, aac, m4a, ogg or opus, you can choose the bit rate. Otherwise it depends on the compression level.
  - Lossy wv files are unpacked without their correction file (wvc). ape works from version 3.80. A tta with a password needs that password.
- Game files give the files inside as they are. Code stays machine code and is not turned back into source.
  - Unity: items with a name are in a folder for each kind. Textures become png, dds, ktx, astc or crn, in the compression they are stored in. Unity stores them upside down, so textures other than png may look flipped. Sounds keep their format, such as fsb, and items without a common format, such as meshes, are .dat files. The original files are in the files folder.
  - Unreal Engine: files compressed with Oodle (Kraken, Mermaid, Selkie, Leviathan) and the newer containers (utoc, ucas) are extracted too. utoc and ucas have to be in the same folder.
  - Sounds of games: the Vorbis of Wwise and FMOD moves to ogg files without being compressed again. The others become wav. Sounds without a stored name get numbers.
  - mpq: without a file list, numbers are used as names, and some encrypted files that need their name cannot be extracted. Patch files are unsupported.
  - Nintendo DS and 3DS: narc, LZ10 and LZ11 files inside are unpacked too. Encrypted 3DS files, Wii discs, and Godot pck files open with their keys. An encrypted program in a pbp of the PSP comes out as it is.
  - CDs: if the list of the tracks (cue, gdi, ccd, mds) is next to a bin, img or mdf, opening that file also gives the separate tracks. Music tracks become wav files, with their titles as names if the image has them (CD-TEXT). The pause before a track is left out. Encrypted mdx files are not supported. XA sound and video files of the PlayStation come out as whole sectors of 2352 bytes.
  - Only version 5 of chd is supported, without parent files.
- EXT supports volumes with direct and indirect blocks or extents. If a volume was not shut down cleanly, the changes in its journal are included, and the file itself stays as it is. Encryption, inline data, bigalloc and fast commit journals are unsupported. CramFS supports little-endian images with 4 KiB pages and standard block pointers.
- Btrfs includes subvolumes and compression (zlib, lzo, zstd). ZFS includes all datasets and compression (lz4, gzip, zstd, lzjb, zle). Both work from a single disk or one side of a mirror, but not if the data is spread over several disks (RAID) or encrypted. Changes that are only in the journal of XFS are missing.
- EROFS can be compressed (lz4, lzma, deflate, zstd). Encrypted files of F2FS and UBIFS are unsupported. ReFS works in the versions 3.x (Windows 10 and later).
- UEFI firmware gives the drivers and programs in its volumes with their names, also from compressed parts (LZMA, Tiano, EFI, Brotli, gzip). A dump of a whole Intel chip is split into its areas (BIOS, ME, and others). The ME area stays as it is.
- psarc works with zlib and lzma. If its list is encrypted, it needs the key.
- Images with partitions (MBR with logical partitions, GPT, 512-byte sectors) show the files of each partition in partition-N. A partition with an unknown file system comes out as partition-N.img.
- Virtual disks and Android Sparse v1 show the files inside. If the file system is unknown, they produce one .raw file, which needs free space for the full virtual disk. VHD and VHDX (fixed, dynamic, differencing), VDI, QCOW and QCOW2 (also compressed), and VMDK (also split and compressed) are supported. A disk that is based on another file needs that file next to it. The encryption of these formats is not supported. The size limit is 2 TiB with additional block and fragmentation limits.
