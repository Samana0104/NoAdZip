# NoAdZip

[English](../README.md) | **한국어**

광고 없음. 요금 없음. 압축만.

Qt Widgets로 만드는 데스크톱 압축 프로그램. 모든 압축 방식을 외부 라이브러리 없이 이 저장소에서 직접 구현했다.

> 만드는 중: 압축 파일을 열고 풀 수 있다. 압축하는 코드도 있지만 아직 화면에 버튼이 없다.

## 지원 형식

| | 열기와 풀기 |
|---|---|
| 많이 쓰는 형식 | zip(zipx, jar, apk, docx 등 포함), 7z, rar(RAR 2~7), tar, iso |
| 국산 | alz, egg |
| 파일 하나짜리, 또는 tar와 함께 | gz, bz2, xz, lzma, lz, zst, lz4, lzo, br, Z |
| Windows | cab, msu, msi, msp, wim, esd, swm, chm |
| 리눅스와 맥 | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip |
| 디스크 이미지 | iso, udf, FAT 이미지(img, ima, vfd, st) |
| 옛 형식 | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx(아미가), uue |

자동 풀림 파일(zip, 7z, rar 등), 분할 압축, 암호(zip의 AES와 ZipCrypto, 7z, rar, alz, egg, ace, arj, arc)도 지원한다.

| | 만들기 (아직 코드만) |
|---|---|
| 폴더 가능 | zip, 7z(둘 다 AES-256 암호 가능), tar, tar.gz, tar.bz2, tar.xz, tar.zst, tar.lz4, tar.lz |
| 파일 하나 | gz, bz2, xz, zst, lz4, lz |

지원하지 않는 것: RAR 1.5의 압축과 RAR 2의 암호, PKZIP의 강력한 암호화, cab의 Quantum, iso 안의 압축된 파일(zisofs), 맥 디스크 이미지(dmg), 가상 디스크. RAR는 라이선스가 허락하지 않아 만들 수 없다.

## 빌드

Qt 6.12 (Widgets), CMake 3.25 이상, Ninja가 필요하다. Windows에서는 Qt의 MinGW 64-bit 키트를 설치한다.

| 명령 | 결과 |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`. Qt가 없는 PC에서도 바로 실행된다 |

리눅스와 맥에서는 `linux-debug`, `linux-dist`, `macos-release`처럼 앞에 OS 이름을 붙인다. 아직 시험해 보지 않았다. `clang-debug`는 Windows에서 Clang으로 빌드한다.

프리셋은 설치된 Qt 중 가장 높은 버전과 그에 맞는 컴파일러를 자동으로 찾는다. Qt가 기본 위치(`C:/Qt`~`F:/Qt`, `~/Qt`)에 없으면 환경 변수 `QT_ROOT`에 Qt 폴더를 적는다. VSCode에서는 `CMake: Select Configure Preset`에서 프리셋을 고른다.

`build/debug`와 `build/release`에는 Qt DLL이 없으므로 VSCode에서 실행한다. 더블클릭으로 실행하려면 `build/dist`를 쓴다.

디버그 프리셋은 테스트도 빌드한다. `ctest --preset debug`로 실행한다.

화면은 Qt Designer(Qt 폴더의 `6.12.1/mingw_64/bin/designer.exe`)에서 `Design/*.ui`를 열어 고친다.

## 폴더

```
CMake/             Qt와 컴파일러를 찾는 툴체인 파일
Design/            Qt Designer 화면 (모양만)
Licenses/          외부 코드의 라이선스
Res/               아이콘, 언어별 문자열, 스타일, 데이터 표
Src/
  main.cpp         시작점
  App/             서비스 조립 (NApplication)
  Ui/              창과 모델
  Core/            작업 실행, 디스크에 풀기, 형식 목록
  Format/          압축 형식별 읽기와 쓰기
  Compress/        압축 방식
  Decompress/      압축 해제 방식
  Crypto/          암호화와 암호
  Stream/          바이트 입출력, 파일 접근, 체크섬
  Manager/         앱 전체가 함께 쓰는 서비스 (문자열 표)
  Util/            데이터 경로, 공용 도구
  System/          앱 전체 상수 (이름, 버전)와 설정
Tests/             테스트와 시험용 압축 파일
```

각 폴더는 `Inc`(헤더)와 `Src`(소스)로 나뉜다. 자세한 작업 규칙은 [AGENTS.md](../AGENTS.md)에 있다.

## 데이터

설정은 `%APPDATA%/NoAdZip`에 저장한다. 환경 변수 `NOADZIP_HOME`으로 바꿀 수 있다.
