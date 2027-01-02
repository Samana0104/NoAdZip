# 지원 형식

[English](FORMATS.md) | **한국어** | [README로 돌아가기](README.ko.md)

| | 열기와 풀기 |
|---|---|
| 많이 쓰는 형식 | zip(zipx, jar, apk, docx 등 포함), 7z, rar(RAR 2~7), tar, iso |
| 국산 | alz, egg |
| 파일 하나짜리, 또는 tar와 함께 | gz, bz2, xz, lzma, lz, zst, lz4, lzo, br, Z, lzfse, sz(Snappy), pbzx |
| 암호를 건 파일 하나 | AES Crypt(aes), OpenPGP(gpg, pgp, asc) |
| Windows | cab, msu, msi, msp, wim, esd, swm, chm, 설치 파일(NSIS, Inno Setup, InstallShield, WiX) |
| 리눅스와 맥 | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip, dmg, Apple Archive(aar, yaa) |
| 디스크 이미지 | iso, udf, isz(UltraISO), FAT 이미지(img, ima, vfd, st), DiskCopy(dc42, image), 아타리 msa, 아미가 dms |
| 암호화한 디스크 | BitLocker, LUKS 1과 2, VeraCrypt와 TrueCrypt(hc, tc) |
| 안드로이드 | super.img, payload.bin(업데이트), boot.img |
| 앱과 펌웨어 | Electron ASAR, Intel HEX (hex, ihex, ihx), UEFI 펌웨어(fd, fv, cap, rom), Chromium의 pak, ICU의 dat |
| 파일 시스템 | ext2, ext3, ext4, XFS, Btrfs, ZFS, F2FS, UFS, EROFS, CramFS, JFFS2, UBIFS(UBI 포함), NTFS, ReFS, exFAT, HFS, HFS+, MFS, APFS, 아미가(adf, hdf), 코모도어(d64, d71, d81) |
| 백업 | zpaq |
| 데이터베이스 | SQLite(db, db3, sqlite, sqlite3) |
| 문서 | hwp, hwpx, doc, xls, ppt(와 dot, xlt, pps, pot), docx, xlsx, pptx, rtf, pdf |
| 전자책과 글꼴 | Kindle(mobi, azw, azw3, prc), Palm(pdb), woff, woff2 |
| 메일 | eml, emlx, mht, mhtml, mbox, Outlook(msg, oft, pst, ost), winmail.dat(tnef) |
| 3D 모델 | glb, gltf, vrm, drc, fbx, blend, usd, usda, usdc, usdz, dae, zae, 3ds, prj, stl, ply, 3mf, 3dm, vox, pmx, pmd, lwo, lxo, x, ms3d, md5mesh, mdl(Quake, Half-Life), md2, md3, abc, off, amf, x3d, x3dv, wrl(VRML 2), ac, ase, b3d, smd, iqm, dxf, mesh.xml(Ogre), irrmesh, ogex, max |
| 영상 컨테이너 | avi, mp4, mov, qt, m4v, 3gp, 3g2, f4v, mkv, webm, mk3d, ts, mts, m2ts, m2t, mpg, mpeg, vob, mod, ps, flv, ogv, ogm, wmv, asf, mxf, ivf, Flash(swf) |
| 영상 스트림 | h264, 264, avc, h265, 265, hevc, h266, 266, vvc, m1v, m2v, mpv, m4v, obu, av1 |
| 음악 | mp3, mp2, mp1, aac, m4a, m4b, m4r(AAC, ALAC, FLAC), ogg, oga(Vorbis, FLAC), opus, flac, ape, wv, tta, shn, caf, wav, w64, aiff, au, dsf, dff, 게임 소리(wem, hca, adx) |
| 음반 이미지 | cue(bin, wav, flac, ape 등과 함께), nrg, ccd/img, mds/mdf, cdi, toc(cdrdao), SACD iso |
| 음악의 표지와 정보만 | mpc, wma, tak, ofr, spx |
| 실행 파일 | Windows PE(exe, dll, sys, ocx, scr 등), 리눅스 ELF(so, ko, o, 확장자 없는 파일), 맥 Mach-O(dylib, bundle, 유니버설 포함), 파일 하나로 묶은 .NET 프로그램, PyInstaller로 만든 프로그램 |
| 파티션 | MBR, GPT, 아미가의 RDB, 리눅스의 LVM 2와 RAID 1, WIC 이미지 |
| 가상 디스크 | Android Sparse, VHD, VHDX, VDI, QCOW, QCOW2, VMDK |
| PC 게임 | Unreal Engine(pak, utoc, ucas), pak(Quake), wad(Doom, Quake, Half-Life), pk3, vpk, gma, bsa, ba2, mpq(w3x, scx 등), Unity(assets, bundle, unity3d), pck(Godot), rpa(Ren'Py), xp3(KiriKiri), rgssad, rgss2a, rgss3a(RPG Maker), GameMaker(win, unx, dat), id Tech(resources, pack, streamdb), 라그나로크 온라인(grf, gpf), EA의 big, package(심즈, Spore, Jai), spc(단간론파 V3) |
| 게임 소리와 CRI | Wwise(bnk, pck), FMOD(fsb, bank, resource), CRI(cpk, awb, acb) |
| 게임기 | nds, dsi, narc, 3ds(cci), cia, cxi, 3dsx, GameCube와 Wii(gcm, iso, rvz, wia, gcz, ciso, wbfs), Switch(nsp, xci, pfs0, hfs0), PlayStation과 Dreamcast(bin/cue, gdi, chd), PSP(cso, zso, pbp), PlayStation 3와 4(psarc), PS Vita(vpk), param.sfo, Xbox와 Xbox 360(xiso) |
| 옛 형식 | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx(아미가), StuffIt(sit, sea), Compact Pro(cpt), BinHex(hqx), MacBinary, uue, xxe, b64, yenc |

자동 풀림 파일(zip, 7z, rar 등), 분할 압축, 암호(zip의 AES와 ZipCrypto, 7z, rar, alz, egg, ace, arj, arc, dmg, APFS, zpaq, pdf, Inno Setup, AES Crypt, OpenPGP, FMOD, 워드·엑셀·파워포인트 문서, 암호화한 디스크)도 지원한다.

지원하지 않는 것: RAR 1.5의 압축과 RAR 2의 암호, PKZIP의 강력한 암호화, macOS 10.5 이전의 암호화된 dmg.

### 게임의 키

암호화된 게임 파일은 그 게임의 키가 있어야 열린다. 앱에는 키가 들어 있지 않다. 가지고 있는 키를 암호 칸에 넣거나, 앱의 데이터 폴더에 `keys.txt`를 만들어 `이름=키`를 한 줄에 하나씩 적는다. 키는 16진수나 Base64로 적는다. 데이터 폴더는 Windows에서는 `%APPDATA%\NoAdZip`, 리눅스에서는 `~/.local/share/NoAdZip`, 맥에서는 `~/Library/Application Support/NoAdZip`이다.

| 파일 | 이름 |
|---|---|
| Unreal Engine의 pak, utoc | `unreal` |
| Godot의 pck | `godot` |
| psarc | `psarc` |
| Wii 디스크 | `wii-common`, 한국판은 `wii-common-1` |
| CRI의 소리(hca, awb) | `cri` |
| 3DS | 게임기의 키 이름 그대로(`slot0x2CKeyX`, `common0` 등) |

같은 이름을 여러 번 적으면 차례로 시도한다. Switch의 nsp와 xci는 묶음만 풀고, 안에 든 암호화된 파일은 그대로 꺼낸다.

### 지원하지 않기로 한 것

- 만든 회사만 아는 구조이거나 확인할 샘플을 구하지 못한 것: Bink 2, MapleStory의 wz, NScripter의 sar와 nsa, FreeArc, DAA, pea, lrz, PMA
- 안에 든 것이 거의 없는 옛 컴퓨터의 것: Apple II와 코모도어 테이프(t64) 이미지, 1990년대 DOS의 드문 압축 형식
- 풀면 오히려 쓸 수 없게 되는 것: git의 pack, flatpak(OSTree)
- UPX와 Nuitka로 만든 실행 파일의 원래 내용
- 애플의 암호화 중 FileVault 2(CoreStorage)와 aea

## 만들기 (아직 코드만)

확장자를 보고 형식을 정한다. 형식마다 파일을 넣는 칸이 있고, 파일은 이름을 보고 맞는 칸에 들어간다. 푼 폴더를 그대로 넣으면 다시 만들 수 있는 형식이 많다.

| | 만들 수 있는 것 |
|---|---|
| 많이 쓰는 형식 | zip, zipx, 7z, egg, alz, tar(아래의 파일 하나짜리와 함께도 가능), zpaq |
| 파일 하나 | gz, bz2, xz, zst, lz4, lz, lzma, z, br, lzo, lzfse, sz(Snappy), pbzx |
| 암호를 건 파일 하나 | aes(AES Crypt), gpg |
| zip으로 된 것 | jar, war, ear, apk, aar, ipa, xpi, crx, nupkg, whl, vsix, appx, msix, docx, xlsx, pptx 계열, odt, ods, odp, odg, hwpx, epub, cbz, kmz, pk3, pk4, xps |
| Windows | cab, msu, msi, chm, wim, swm, esd, lib |
| 리눅스와 맥 | deb, rpm, cpio, ar, a, squashfs, snap, AppImage, CramFS, xar, pkg, dmg, yaa |
| 디스크와 파일 시스템 | iso, udf, FAT 이미지(img, ima, vfd, st), ext2(ext3, ext4로도 연결됨), XFS, Btrfs, ZFS, F2FS, UFS, EROFS, JFFS2, UBIFS, UBI, exFAT, HFSX, MFS, NTFS, APFS, adf, hdf, d64, d71, d81, MBR, GPT, wic, VHD, VHDX, VDI, QCOW2, VMDK, Android Sparse, super, boot, dc42, msa, dms |
| 암호화한 디스크 | VeraCrypt(hc), LUKS 1(luks) |
| 문서와 데이터 | doc, xls, ppt, hwp, max(푼 streams 폴더로 다시 만들기), rtf(글과 그림), SQLite(CSV로), Electron ASAR, Intel HEX, UEFI 펌웨어(fd, fv, cap), uue, xxe, b64, yenc, pdf(그림마다 한 쪽), mobi, eml, mht, mbox, woff, woff2 |
| 3D 모델(OBJ와 텍스처로) | glb, gltf, vrm, drc, fbx, blend, usd, usda, usdc, usdz, abc, dae, zae, 3ds, prj, stl, ply, 3mf, amf, 3dm, vox, pmx, pmd, lwo, lxo, x, ms3d, md5mesh, mdl, md2, md3, off, x3d, x3dv, wrl, ac, ase, b3d, smd, iqm, dxf, mesh, mesh.xml, irrmesh, ogex |
| 영상 | 위 영상 형식의 구성 파일로 복원. 이미지로 avi, mp4, mov, qt, m4v, mkv 만들기. VP8·VP9 IVF로 mkv, webm 만들기 |
| 음악 | mp3, aac, m4a, m4b, m4r(AAC, ALAC), ogg, oga(Vorbis), opus, flac, ape, wv, tta, shn, wav, rf64, w64, aiff, aifc, au, caf, dsf, dff, adx, wem |
| 음반 이미지 | cue, toc, nrg, ccd, mds, cdi, gdi, chd |
| PC 게임 | pak(Quake, Unreal Engine), wad, vpk, gma, bsa, ba2, mpq(w3x, scx 등), pck, rpa, rgssad, rgss2a, rgss3a, xp3, Unity(assets, bundle, unity3d), grf, gpf, big, package, spc, GameMaker와 ICU의 dat, Chromium의 pak, cpk, awb, fsb, bnk |
| 게임기 | nds, dsi, narc, cci, cia, cxi, cfa, 3dsx, nsp, gcm, wbfs, rvz, wia, gcz, ciso, cso, zso, pbp, psarc, PS Vita의 vpk, param.sfo(CSV로), xiso |
| 옛 형식 | lzh, arj, zoo, arc, ark, sq, ace, sqz, lzx(아미가), sit, cpt, hqx, macbin |

암호는 zip, zipx, 7z, egg, zpaq, aes, gpg, hc, luks(AES-256)와 alz(ZipCrypto)에 걸 수 있다. aes, gpg, hc, luks는 암호가 꼭 있어야 한다.

아직 만들지 못하는 것:

- 압축 방식을 새로 만들어야 하는 것: wma, mpc, tak, ofr, hca
- 압축하지 않고 저장만 하는 것: ace, sqz, lzx(아미가). cab과 msi는 MSZIP으로만, esd는 LZMS가 아니라 wim과 같은 LZX로 압축한다.
- 만들 수 없는 것: rar(라이선스가 허락하지 않음), xip(애플의 서명이 필요함), xci(닌텐도의 서명이 필요함), azw3(아마존만 만드는 구조)
- 만들 이유가 없는 것: 실행 파일(exe, dll, ELF, Mach-O)은 컴파일러가 만든다. msp는 두 설치 파일의 차이라서 넣을 파일이 없다. Inno Setup, InstallShield, WiX의 설치 파일과 .NET, PyInstaller의 프로그램은 그 도구의 실행 코드가 있어야 한다.
- 프로그램이 자기 데이터를 담는 것이라 밖에서 만들 일이 없는 것: pst, ost, winmail.dat, payload.bin, swf, utoc, id Tech의 묶음, FMOD의 bank, CRI의 acb
- 잘못 만들면 데이터를 잃을 수 있어서 읽기만 하는 것: BitLocker, LVM, RAID, 옛 HFS(HFSX로 만든다)
- ReFS는 구조가 공개되지 않아서 읽기만 한다. 만든 것이 맞는지 확인할 방법이 없다.

만들 때의 제한:

- iso, wim과 hc, luks가 아닌 디스크 이미지는 암호를 걸 수 없다. alz는 형식에 ZipCrypto밖에 없어서 암호가 약하다.
- iso에는 이름이 모두 남지만, Windows 탐색기나 7-Zip처럼 Joliet 이름만 읽는 프로그램에서는 앞의 103자만 보인다. alz에는 CP949에 있는 글자로 된 이름만 넣을 수 있다.
- 폴더가 없는 형식(ar, lib, arc, uue)에는 파일 이름만 남는다. 심볼릭 링크는 저장할 곳이 있는 형식에만 들어간다.
- crx는 만들 때마다 새 키로 서명한다. 그래서 확장 프로그램의 ID도 매번 바뀌고, Chrome 웹 스토어에 올린 것과 같은 ID로는 만들 수 없다. manifest.json이 꼭 있어야 한다.
- msi는 파일을 사용자 폴더에 복사하는 설치 파일이다. 레지스트리, 서비스, 바로 가기는 넣지 않는다. 배포 패키지(msi, appx, msix, apk, rpm, pkg 등)에는 서명을 하지 않는다. 서명을 요구하는 시스템에는 따로 서명해야 설치된다.
- 3D 모델에는 뼈대와 움직임이 없다. 형식에 따라 색이나 텍스처가 빠지고, 가진 것 중 가장 가까운 것으로 바뀐다. vox는 모양을 작은 상자로 바꾼다.
- vrm은 사람 모양의 뼈대가 있는 glb를 넣으면 뼈의 이름을 보고 맞춘다(Mixamo, VRoid, Blender, Unreal, MMD). OBJ를 넣으면 간단한 뼈대를 새로 만든다.
- 음반 이미지는 CD 음질(44.1 kHz, 16비트, 스테레오)의 곡이나 데이터 트랙으로 만든다.
- 게임기용 파일에는 서명과 암호화를 하지 않아서, 개조하지 않은 게임기에서는 실행되지 않는다.
- mdf와 bin은 mds와 cue를 만들 때 함께 생긴다.
- br은 Brotli에 들어 있는 낱말 사전을 쓰지 않아서, 아주 작은 글은 다른 도구보다 조금 커진다. woff2는 글자 모양을 바꿔서 줄이는 방식을 쓰지 않아서 다른 도구보다 20%쯤 크다.
- wem과 fsb는 압축하지 않은 소리로 만든다. 게임은 똑같이 재생한다.
- 옛 맥의 형식(sit, cpt, hqx, macbin, MFS)은 파일 옆의 `._이름` 파일(AppleDouble)에서 리소스를 읽는다. 풀 때도 같은 이름으로 나온다.
- adf는 880 KB에 안 들어가면 hdf로 만들어야 한다. d64, d71, d81과 MFS에는 폴더가 없다.
- 파일 시스템의 이미지는 넣은 파일에 맞는 크기로 만든다. 디스크 크기를 정하면 나머지는 빈 공간이 된다. Btrfs, ZFS, UBIFS, JFFS2, EROFS는 압축 방식을 고를 수 있다.
- JFFS2, UBIFS, UBI는 쓸 플래시 메모리의 지우기 블록과 페이지 크기를 맞춰야 연결된다.
- exFAT에는 링크를 넣을 수 없고, 대소문자만 다른 이름이 한 폴더에 있으면 만들지 않는다.
- UEFI 펌웨어는 푼 폴더를 고쳐서 다시 만들거나, efi 파일들로 새 볼륨을 만든다. volume.csv가 있으면 순서와 자리를 그대로 지킨다. 부팅 초기에 도는 코드는 주소가 정해져 있어서, 그 앞의 크기가 바뀌면 실행되지 않는다. 제조사의 서명도 다시 만들 수 없으니 실제 메인보드에 바로 쓰지 않는 것이 좋다.

## 이미지와 패키지 읽기 범위

- NTFS는 압축 파일, 희소 파일, CompactOS 파일을 읽고 암호화된 파일(EFS)은 읽지 못한다. APFS는 암호화된 볼륨(볼륨이나 사용자의 암호 필요)과 봉인된 시스템 볼륨을 읽는다. 데이터가 디스크 두 개에 나뉜 Fusion 드라이브는 읽지 못한다. 볼륨이 dmg 안에 있어도 된다.
- NSIS 설치 파일은 설치될 파일을 보여준다. 제거 프로그램은 설치 파일이 하는 것과 같은 방법으로 만들어서 보여준다. 변수로 정해지는 이름은 `$TEMP`처럼 변수 그대로 남긴다.
- Inno Setup(4.0.10~7, 암호 포함), InstallShield(data1.cab과 통짜 exe), WiX 번들도 설치될 파일을 보여준다.
- BitLocker는 암호나 48자리 복구 키로 연다. 암호화나 해제가 끝나지 않은 드라이브, 키 파일이나 TPM만으로 잠긴 드라이브는 열지 못한다. LUKS와 VeraCrypt는 AES만 지원한다. VeraCrypt의 숨은 볼륨은 그 암호를 넣으면 열리고, PIM과 키 파일은 지원하지 않는다. 안에 든 파일 시스템까지 한 번에 보여준다.
- LVM 2의 일반 볼륨과 리눅스 RAID 1의 한쪽 디스크를 읽는다. 여러 디스크에 나뉜 볼륨과 다른 RAID는 읽지 못한다.
- OpenPGP는 암호로 잠근 파일과 서명만 한 파일을 푼다. 공개 키로 잠근 파일은 개인 키가 필요해서 풀지 않고, 서명이 맞는지는 확인하지 않는다.
- zpaq는 파일마다 가장 새로운 버전을 보여준다. 경로 앞의 드라이브 문자와 슬래시는 뺀다.
- ASAR 내부에 저장된 파일을 풀며 SHA-256 값이 있으면 검사한다. 링크와 외부 .unpacked 파일은 건너뛰고 오류를 알린다.
- Intel HEX는 연속된 주소 구간마다 시작 주소를 이름으로 한 .bin 파일을 만든다. 겹치는 레코드는 거부한다. 데이터 합계는 최대 64 MiB다.
- SQLite는 표마다 CSV 파일을 만들고, 표의 구조와 관계(외래 키), 인덱스, 뷰, 트리거는 schema.sql에 담는다. CSV는 Excel에서 바로 열리도록 BOM이 있는 UTF-8이다. NULL은 빈칸, 빈 글자는 `""`, BLOB은 `X'16진수'`로 적는다. 옆에 `-wal` 파일이 있으면 거기 남은 변경도 반영한다. 계산으로만 있는 열(VIRTUAL)과 가상 테이블은 CSV에 넣지 않고, 쓰다가 만 `-journal` 파일은 되돌리지 않는다. 암호화된 DB(SQLCipher)는 열 수 없다.
- 실행 파일 안에 압축 파일이 들어 있으면(자동 풀림 파일, NSIS, AppImage) 그 내용을 보여주고, 아니면 실행 파일 자체를 뜯는다.
  - Windows: resources 폴더에 아이콘과 커서(ico, cur), 비트맵(bmp), 문자열과 버전 정보(txt), 매니페스트(xml)를 넣고, 대화 상자와 메뉴 같은 나머지 리소스는 원본 그대로 꺼낸다. sections 폴더에는 섹션을, 그 밖에 서명과 파일 끝에 붙은 데이터를 꺼낸다.
  - 리눅스와 맥: 섹션마다 파일을 만든다. 압축된 디버그 섹션은 풀어 준다. 유니버설 파일은 프로세서마다 폴더를 나눈다.
  - 코드는 기계어 그대로이며 소스로 되돌리지 않는다. UPX로 압축된 프로그램의 원래 내용과 .NET의 관리 리소스는 풀지 않는다.
- 문서에서는 글과 그림, 첨부 파일을 꺼낸다. 글꼴, 표 모양, 쪽 배치는 되살리지 않는다.
  - hwp, doc, rtf는 본문을 document.txt로 꺼낸다. doc와 rtf의 머리글과 메모, doc의 각주는 따로 txt가 된다. ppt는 슬라이드마다 txt 하나와 발표자 노트를, xls는 시트마다 CSV 하나를 만든다. CSV의 수식 칸에는 마지막으로 계산된 값을 넣는다.
  - 그림은 images, 문서 안에 넣은 다른 문서와 파일은 attachments, 매크로 소스는 macros, 소리는 sounds 폴더에 있다. 문서 파일의 원래 내용은 streams 폴더에 그대로 있다.
  - docx, xlsx, pptx, hwpx는 zip이라서 안에 든 파일을 그대로 보여주고, 매크로가 있으면 소스를 macros 폴더에 더한다.
  - 암호가 걸린 hwp는 열지 못한다. 배포용 hwp는 미리보기 글과 그림까지만 꺼낸다. doc, xls, ppt의 암호는 RC4만 지원하고 오래된 XOR 방식은 지원하지 않는다.
  - 링크의 주소와 글머리 번호는 글에 넣지 않는다. doc의 표에 빈칸이 있으면 줄이 나뉠 수 있다. Word 2, Excel 4, PowerPoint 95와 그 이전 버전, hwp 3.0은 지원하지 않는다.
  - pdf는 쪽마다 글을 꺼내고 그림, 글꼴, 첨부 파일을 따로 담는다. 글이 그림으로만 들어 있는 스캔 문서에서는 그림만 나온다. 인증서로 잠근 pdf는 열지 못한다.
- 메일은 글과 첨부 파일로 나눈다. pst와 ost는 폴더마다 메일을 eml로 만든다. 연락처와 일정도 eml이 된다.
- Kindle 책은 글(html), 그림, 글꼴을 꺼낸다. 아마존에서 산 책의 잠금(DRM)은 풀지 않는다.
- 3D 모델은 물체마다 OBJ 파일 하나로 바꿔 meshes 폴더에 넣고, 색과 질감은 materials.mtl에 적는다. 파일에 들어 있는 텍스처와 미리보기 그림은 그대로 꺼낸다. 압축된 모양(Draco, meshopt)도 푼다.
  - 뼈대와 움직임은 꺼내지 않는다. 물체는 파일에 저장된 위치에 놓인다. Quake의 mdl, md2, md3만 움직임의 단계마다 OBJ를 만든다.
  - blend(2.4~5.0): 그림, 소리, 글꼴, 글도 꺼낸다. 아직 적용하지 않은 모디파이어의 결과와 점의 색은 넣지 않는다.
  - 3mf, usdz, zae는 zip이라서 안에 든 파일을 그대로 보여주고 meshes 폴더를 더한다. kmz와 압축된 amf도 같다. usd가 가리키는 다른 usd 파일과 상자, 공 같은 기본 도형도 읽지만, PointInstancer와 다른 usdz 안을 가리키는 파일은 읽지 않는다.
  - abc(Alembic)는 첫 순간의 모양만 꺼내고, 예전 HDF5 방식의 파일은 읽지 못한다.
  - dxf는 글로 된 파일의 면과 선만 꺼낸다. 이진 dxf와 곡면, VRML 1은 지원하지 않는다.
  - 3dm(Rhino)은 저장된 메시만 꺼내고 곡면은 바꾸지 않는다. max(3ds Max)는 안에 든 스트림을 그대로 꺼낸다.
  - c4d, skp, dwg와 Source 엔진의 mdl은 지원하지 않는다.
- 영상 만들기에는 이미지나 추출한 구성 파일이 든 폴더를 사용한다.
  - PNG 또는 3채널 기본 방식(baseline) JPEG 중 한 종류로 크기가 같은 이미지를 넣는다. 파일 이름순이므로 번호의 자릿수를 맞춘다. 기본은 초당 30프레임이고 fps.txt에 25 또는 30000/1001처럼 적어 바꿀 수 있다. 최대 100만 장, 한 장에 4096×2160개 픽셀까지 지원한다.
  - AVI·MKV는 불투명 PNG(채널당 8비트 이하)를 RGB24로 무손실 압축(LCL ZLIB)하고 JPEG는 Motion JPEG로 묶는다. MP4·MOV·QT·M4V는 PNG·JPEG 프레임을 그대로 넣는다. 이 방식은 재생기마다 지원 여부가 다르다. 이 앱에서 만든 이미지 영상은 다시 이미지와 fps.txt로 풀 수 있다.
  - MKV·WebM은 VP8 또는 VP9가 든 IVF 파일 한 개로도 만들 수 있다. 새로 만든 영상에는 소리가 없다.
- **기존 영상 풀기**는 형식에 따라 결과가 다르다. 소리 없는 단일 트랙 AVI 중 비압축 RGB24·LCL ZLIB(필터와 분할 없음)는 PNG로, Motion JPEG는 JPG로 푼다.
  - 그 밖의 영상은 트랙이나 패킷별로 분리한다. MP4·MOV·MKV의 4바이트 길이 필드와 설정 정보가 있는 AVC·HEVC는 Annex B(.h264, .h265)로, Ogg는 스트림별 .ogg로 꺼낸다. TS는 PID별, MPEG-PS는 PES 스트림별로 묶는다. .bin에는 압축된 트랙 데이터, 자막, 첨부 파일 또는 컨테이너 정보가 들어 있다. 단독으로 재생할 수 없는 파일도 있다.
  - layout.nazv가 있는 폴더는 모든 파일을 그대로 두고 원래 형식으로 저장하면 바이트 단위로 복원한다. 파일 이름, 크기, 순서 정보가 필요하다. 기존 영상의 코덱 변환이나 임의 트랙 편집은 지원하지 않는다.
  - 원시 H.264·HEVC·VVC는 시작 코드와 시퀀스 헤더가 있는 스트림, AV1은 시간 구분자로 시작하고 길이가 있는 OBU 스트림을 처리한다. 영상 전체를 픽셀로 디코딩하지 않고 설정과 압축 데이터를 나눈다. ASF는 고정 길이 패킷을 지원한다. 암호화된 미디어를 해독하지 않는다.
  - 받다가 끊기거나 녹화가 중간에 멈춰 끝이 잘린 영상은 손상된 파일로 본다. TS만 마지막 패킷이 잘려 있어도 연다. 트랙이 400만 조각보다 많이 섞인 영상(아주 긴 TS 녹화 등)은 열지 못한다.
- 음악은 wav로 푼다. 원본에 체크섬이 있으면 푼 소리를 검사한다. DSD(dsf, dff, SACD)는 dsf가 된다.
  - 파일 안에 cue가 있거나 같은 이름의 cue가 옆에 있으면 곡마다 나눈다. 곡 앞의 쉬는 시간은 앞 곡의 끝에 붙는다.
  - 표지는 cover.jpg처럼 그림 파일로, 제목과 가수 등은 tags.txt로, 가사는 lyrics.txt나 lrc로 꺼낸다. 여러 파일로 된 앨범의 cue를 열면 모든 곡이 한 번에 나온다.
  - wma, Musepack, Speex, TAK, OptimFROG는 소리로 풀지 않고 표지와 정보만 꺼낸다. AAC는 LC, Main, HE-AAC(v2 포함)를, mp4는 MP3도 지원한다. MPEG-4 ALS와 MLP(TrueHD)는 지원하지 않는다.
  - 음악을 만들 때 mp3, aac, m4a, ogg, opus는 비트레이트를 고를 수 있다. 고르지 않으면 압축 수준에 맞춰 정한다.
  - 손실 방식으로 만든 wv는 보정 파일(wvc) 없이 푼다. ape는 3.80 이후 버전을 지원한다. 암호가 걸린 tta는 암호를 넣으면 풀린다.
- 게임 파일은 안에 든 파일을 그대로 꺼낸다. 코드는 기계어 그대로이고 소스로 되돌리지 않는다.
  - Unity: 이름이 있는 항목을 종류별 폴더에 넣는다. 텍스처는 저장된 압축 방식 그대로 png, dds, ktx, astc, crn이 되며, Unity가 위아래를 뒤집어 저장하므로 png가 아닌 텍스처는 뒤집혀 보일 수 있다. 소리는 fsb 등 원래 형식이고, 메시처럼 바꿀 형식이 없는 항목은 .dat이다. 원본 파일은 files 폴더에 있다.
  - Unreal Engine: Oodle(Kraken, Mermaid, Selkie, Leviathan)로 압축한 것과 새 형식(utoc, ucas)도 푼다. utoc와 ucas는 같은 폴더에 함께 있어야 한다.
  - 게임 소리: Wwise와 FMOD의 Vorbis는 다시 압축하지 않고 ogg로 옮긴다. 나머지는 wav가 된다. 이름이 따로 저장되지 않은 소리는 번호로 나온다.
  - mpq: 파일 목록이 없으면 이름 대신 번호를 쓰고, 이름을 알아야 풀리는 일부 암호화된 파일은 풀지 못한다. 패치 파일은 지원하지 않는다.
  - 닌텐도 DS와 3DS: 안에 든 narc, LZ10, LZ11 파일까지 푼다. 암호화된 3DS와 Wii, Godot pck는 키가 있으면 푼다. PSP의 암호화된 pbp는 안의 실행 파일을 그대로 꺼낸다.
  - CD: 목록 파일(cue, gdi, ccd, mds)이 옆에 있으면 bin, img, mdf만 열어도 트랙을 나눈다. 음악 트랙은 wav가 되고, 이미지에 곡 제목(CD-TEXT)이 있으면 파일 이름에 넣는다. 곡 앞의 쉬는 시간은 넣지 않는다. 암호화된 mdx는 지원하지 않는다. PlayStation의 XA 소리와 영상 파일은 2352바이트 섹터 그대로 꺼낸다.
  - chd는 버전 5만 지원하고, 부모 파일이 따로 있는 chd는 지원하지 않는다.
- EXT 볼륨에서 직접·간접 블록과 extent를 읽는다. 정상 종료되지 않은 볼륨은 저널의 변경 내용까지 반영해서 읽고, 원본 파일은 바꾸지 않는다. 암호화, 인라인 데이터, bigalloc, 빠른 커밋(fast commit) 저널은 지원하지 않는다. CramFS는 리틀 엔디언, 4 KiB 페이지, 표준 블록 포인터만 지원한다.
- Btrfs는 서브볼륨과 압축(zlib, lzo, zstd)을, ZFS는 모든 데이터세트와 압축(lz4, gzip, zstd, lzjb, zle)을 읽는다. 디스크 하나나 미러로 된 것만 지원하고, 여러 디스크에 나뉜 것(RAID)과 암호화된 것은 읽지 못한다. 저널에만 있는 XFS의 변경은 반영하지 않는다.
- EROFS는 압축(lz4, lzma, deflate, zstd)된 것도 읽는다. F2FS와 UBIFS의 암호화된 파일은 읽지 못한다. ReFS는 3.x 버전(Windows 10 이후)을 읽는다.
- UEFI 펌웨어는 볼륨 안의 드라이버와 프로그램을 이름대로 꺼낸다. 압축(LZMA, Tiano, EFI, Brotli, gzip)된 구역도 푼다. 인텔 메인보드의 전체 덤프는 영역(BIOS, ME 등)별로 나누고, ME 영역 안은 풀지 않는다.
- psarc는 zlib과 lzma로 압축된 것을 읽는다. 목록이 암호화된 것은 키가 있으면 읽는다.
- 파티션이 있는 이미지(512바이트 섹터의 MBR과 GPT, 논리 파티션 포함)는 partition-번호 폴더에 파티션별 파일을 보여준다. 모르는 파일 시스템은 partition-번호.img로 꺼낸다.
- 가상 디스크와 Android Sparse v1은 안의 파일을 보여준다. 모르는 파일 시스템이면 .raw 한 개로 풀며, 이때 출력 폴더에 가상 용량만큼 여유 공간이 필요하다. VHD와 VHDX(고정·동적·차이), VDI, QCOW와 QCOW2(압축 포함), VMDK(나뉜 것과 압축된 것 포함)를 지원한다. 다른 파일을 바탕으로 한 디스크는 그 파일이 옆에 있어야 한다. 자체 암호화는 지원하지 않는다. 최대 2 TiB이며 블록 수와 조각 수도 제한한다.
