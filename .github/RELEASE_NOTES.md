**English**

Third alpha. The app opens and extracts archives. It cannot create archives yet: the code for it is ready, but the app has no button. Expect bugs, and keep the original archives.

New in this version:

- **3D models**: glb, fbx, blend, usd, 3ds, stl and about 40 other formats become OBJ files with their textures
- **Music**: flac, mp3, m4a, aac, ogg, opus, ape, wv, tta and others become wav files, with covers and tags. Images of albums (cue, nrg, ccd, mds, cdi, SACD) become one file for each track
- **Video**: mp4, mkv, mov, avi, webm, ts and others are split into their picture, sound and subtitle tracks. The pictures are not decoded
- **File systems**: XFS, Btrfs, ZFS, F2FS, UFS, exFAT, EROFS, JFFS2, UBIFS and ReFS
- **Other**: UEFI firmware, and PlayStation psarc and param.sfo files
- **Speed**: bz2, and archives in several parts, are extracted faster

What works and what does not is in [Formats](https://github.com/Samana0104/NoAdZip/blob/main/Docs/FORMATS.md).

| System | File |
|---|---|
| Windows 10/11, Intel or AMD | `windows-x64.zip` |
| Windows 11, ARM | `windows-arm64.zip` |
| Ubuntu 24.04 or later, Intel or AMD | `linux-x64.tar.gz` |
| Ubuntu 24.04 or later, ARM | `linux-arm64.tar.gz` |
| macOS 14.4 or later, Intel and Apple silicon | `macos-universal.dmg` |

- **Windows**: extract the zip and start `NoAdZip.exe`. The app is not signed, so SmartScreen may warn you: choose `More info`, then `Run anyway`.
- **Ubuntu**: extract the file and start `bin/NoAdZip`. If it does not start, run `sudo apt install libxcb-cursor0`.
- **macOS**: the app is not notarized, so macOS blocks it the first time. Try to open it once, then choose `Open Anyway` in System Settings > Privacy & Security.
- 32-bit systems are not supported.

**한국어**

세 번째 알파 버전이다. 압축 파일을 열고 풀 수 있고, 압축하기는 아직 없다. 만드는 코드는 준비됐지만 앱에 버튼이 없다. 버그가 있을 수 있으니 원본 압축 파일은 지우지 말고 보관한다.

새로 들어간 것:

- **3D 모델**: glb, fbx, blend, usd, 3ds, stl 등 40여 가지 형식을 OBJ와 텍스처로 푼다
- **음악**: flac, mp3, m4a, aac, ogg, opus, ape, wv, tta 등을 wav로 풀고 표지와 곡 정보도 꺼낸다. 음반 이미지(cue, nrg, ccd, mds, cdi, SACD)는 곡마다 파일로 나눈다
- **영상**: mp4, mkv, mov, avi, webm, ts 등을 화면, 소리, 자막 트랙으로 나눈다. 화면을 디코딩하지는 않는다
- **파일 시스템**: XFS, Btrfs, ZFS, F2FS, UFS, exFAT, EROFS, JFFS2, UBIFS, ReFS
- **그 밖**: UEFI 펌웨어, PlayStation의 psarc와 param.sfo
- **속도**: bz2와 여러 조각으로 나뉜 압축 파일을 더 빨리 푼다

되는 것과 안 되는 것은 [지원 형식](https://github.com/Samana0104/NoAdZip/blob/main/Docs/FORMATS.ko.md)에 있다.

- **Windows**: 압축을 풀고 `NoAdZip.exe`를 실행한다. 서명이 없어서 SmartScreen 경고가 뜨면 `추가 정보` > `실행`을 누른다.
- **Ubuntu**: 압축을 풀고 `bin/NoAdZip`을 실행한다. 켜지지 않으면 `sudo apt install libxcb-cursor0`을 실행한다.
- **macOS**: Apple 공증을 받지 않아 처음에는 막힌다. 한 번 열어 본 뒤 시스템 설정 > 개인정보 보호 및 보안에서 `그래도 열기`를 누른다.
- 32비트 시스템은 지원하지 않는다.
