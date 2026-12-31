**English**

Second alpha. The app opens and extracts archives. It cannot create archives yet. Expect bugs, and keep the original archives.

New in this version:

- **Games**: files of Unity, Unreal Engine, Godot, RPG Maker, Bethesda and Blizzard games and others, and of consoles such as Nintendo DS, 3DS, GameCube, PlayStation, PSP and Xbox
- **Documents**: text, pictures, sheets, attached files and macros from hwp, doc, xls, ppt and rtf, and Office documents with a password
- **Safety**: archives are read in a separate process, which has fewer rights on Windows and Linux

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

두 번째 알파 버전이다. 압축 파일을 열고 풀 수 있고, 압축하기는 아직 없다. 버그가 있을 수 있으니 원본 압축 파일은 지우지 말고 보관한다.

새로 들어간 것:

- **게임**: Unity, Unreal Engine, Godot, RPG Maker, Bethesda, Blizzard 등의 게임 파일과 닌텐도 DS, 3DS, GameCube, PlayStation, PSP, Xbox 등 게임기 파일
- **문서**: hwp, doc, xls, ppt, rtf의 글, 그림, 시트, 첨부 파일, 매크로. 암호가 걸린 Office 문서
- **안전**: 압축 파일을 별도 프로세스에서 읽는다. Windows와 리눅스에서는 그 프로세스의 권한도 줄인다

되는 것과 안 되는 것은 [지원 형식](https://github.com/Samana0104/NoAdZip/blob/main/Docs/FORMATS.ko.md)에 있다.

- **Windows**: 압축을 풀고 `NoAdZip.exe`를 실행한다. 서명이 없어서 SmartScreen 경고가 뜨면 `추가 정보` > `실행`을 누른다.
- **Ubuntu**: 압축을 풀고 `bin/NoAdZip`을 실행한다. 켜지지 않으면 `sudo apt install libxcb-cursor0`을 실행한다.
- **macOS**: Apple 공증을 받지 않아 처음에는 막힌다. 한 번 열어 본 뒤 시스템 설정 > 개인정보 보호 및 보안에서 `그래도 열기`를 누른다.
- 32비트 시스템은 지원하지 않는다.
