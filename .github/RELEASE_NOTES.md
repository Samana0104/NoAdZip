**English**

Fourth alpha. The app opens and extracts archives. It cannot create archives yet: the code for it is ready, but the app has no button. Expect bugs, and keep the original archives.

New in this version:

- **Games**: Unreal Engine with Oodle and the newer utoc/ucas, GameMaker, id Tech, Ragnarok Online, and sounds of Wwise, FMOD and CRI. Encrypted files of games, 3DS and Wii open if you have the key. The app contains no keys
- **Encrypted disks**: BitLocker, LUKS, and VeraCrypt
- **Documents and mail**: pdf, Kindle books, web fonts, eml, mbox, and data files of Outlook (pst, ost)
- **Setup programs**: Inno Setup, InstallShield, and WiX, and programs made with PyInstaller or packed into one file with .NET
- **Disks**: VHDX, more kinds of VMDK and QCOW2, super.img and payload.bin of Android, and disks of the Amiga, the Commodore 64 and old Macs
- **Other**: Apple Archive, lzfse, Snappy, AES Crypt, GnuPG with a password, StuffIt, and Flash
- **Clearer messages**: if a file does not open, the app says what is missing, such as a key or another part
- **Speed**: encrypted archives and disks open faster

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

네 번째 알파 버전이다. 압축 파일을 열고 풀 수 있고, 압축하기는 아직 없다. 만드는 코드는 준비됐지만 앱에 버튼이 없다. 버그가 있을 수 있으니 원본 압축 파일은 지우지 말고 보관한다.

새로 들어간 것:

- **게임**: Oodle과 새 형식(utoc, ucas)을 쓰는 Unreal Engine, GameMaker, id Tech, 라그나로크 온라인, 그리고 Wwise·FMOD·CRI의 소리. 암호화된 게임 파일과 3DS, Wii는 키가 있으면 열린다. 앱에는 키가 들어 있지 않다
- **암호화한 디스크**: BitLocker, LUKS, VeraCrypt
- **문서와 메일**: pdf, Kindle 책, 웹 글꼴, eml, mbox, 아웃룩 데이터 파일(pst, ost)
- **설치 파일**: Inno Setup, InstallShield, WiX. PyInstaller나 .NET으로 파일 하나로 묶은 프로그램도 푼다
- **디스크**: VHDX, 더 많은 종류의 VMDK와 QCOW2, 안드로이드의 super.img와 payload.bin, 아미가·코모도어 64·옛 맥의 디스크
- **그 밖**: Apple Archive, lzfse, Snappy, AES Crypt, 암호를 건 GnuPG, StuffIt, Flash
- **더 분명한 안내**: 열리지 않을 때 키나 다른 조각처럼 무엇이 필요한지 알려 준다
- **속도**: 암호가 걸린 압축 파일과 디스크가 더 빨리 열린다

되는 것과 안 되는 것은 [지원 형식](https://github.com/Samana0104/NoAdZip/blob/main/Docs/FORMATS.ko.md)에 있다.

- **Windows**: 압축을 풀고 `NoAdZip.exe`를 실행한다. 서명이 없어서 SmartScreen 경고가 뜨면 `추가 정보` > `실행`을 누른다.
- **Ubuntu**: 압축을 풀고 `bin/NoAdZip`을 실행한다. 켜지지 않으면 `sudo apt install libxcb-cursor0`을 실행한다.
- **macOS**: Apple 공증을 받지 않아 처음에는 막힌다. 한 번 열어 본 뒤 시스템 설정 > 개인정보 보호 및 보안에서 `그래도 열기`를 누른다.
- 32비트 시스템은 지원하지 않는다.
