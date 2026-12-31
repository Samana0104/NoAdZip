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
| Windows | cab, msu, msi, msp, wim, esd, swm, chm, NSIS 설치 파일(exe) |
| 리눅스와 맥 | deb, rpm, cpio, ar, squashfs, snap, AppImage, xar, pkg, xip, dmg |
| 디스크 이미지 | iso, udf, FAT 이미지(img, ima, vfd, st) |
| 앱과 펌웨어 | Electron ASAR, Intel HEX (hex, ihex, ihx) |
| 파일 시스템 | ext2, ext3, ext4, CramFS, NTFS, HFS+, APFS |
| 백업 | zpaq |
| 파티션 | MBR, GPT, 위 파티션 표를 쓰는 WIC 이미지 |
| 가상 디스크 | Android Sparse, VHD, VDI, QCOW2, VMDK |
| 옛 형식 | ace, arj, lzh, arc, pak, zoo, sqz, sq, lzx(아미가), uue |

자동 풀림 파일(zip, 7z, rar 등), 분할 압축, 암호(zip의 AES와 ZipCrypto, 7z, rar, alz, egg, ace, arj, arc, dmg, APFS, zpaq)도 지원한다.

| | 만들기 (아직 코드만) |
|---|---|
| 폴더 가능 | zip, zipx, 7z, egg(넷 다 AES-256 암호 가능), alz(ZipCrypto 암호 가능), iso, wim, tar, tar.gz, tar.bz2, tar.xz, tar.zst, tar.lz4, tar.lz |
| 파일 하나 | gz, bz2, xz, zst, lz4, lz |

지원하지 않는 것: RAR 1.5의 압축과 RAR 2의 암호, PKZIP의 강력한 암호화, macOS 10.5 이전의 암호화된 dmg. RAR는 라이선스가 허락하지 않아 만들 수 없다.

만들 때의 제한: iso와 wim은 형식에 암호가 없어서 걸 수 없다. alz는 형식에 ZipCrypto밖에 없어서 암호가 약하다. iso에는 이름이 모두 남지만, Windows 탐색기나 7-Zip처럼 Joliet 이름만 읽는 프로그램에서는 앞의 103자만 보인다. alz에는 CP949에 있는 글자로 된 이름만 넣을 수 있다.

### 이미지와 패키지 읽기 범위

- NTFS는 압축 파일, 희소 파일, CompactOS 파일을 읽고 암호화된 파일(EFS)은 읽지 못한다. APFS는 암호화된 볼륨(볼륨이나 사용자의 암호 필요)과 봉인된 시스템 볼륨을 읽는다. 데이터가 디스크 두 개에 나뉜 Fusion 드라이브는 읽지 못한다. 볼륨이 dmg 안에 있어도 된다.
- NSIS 설치 파일은 설치될 파일을 보여준다. 제거 프로그램은 설치 파일이 하는 것과 같은 방법으로 만들어서 보여준다. 변수로 정해지는 이름은 `$TEMP`처럼 변수 그대로 남긴다.
- zpaq는 파일마다 가장 새로운 버전을 보여준다. 경로 앞의 드라이브 문자와 슬래시는 뺀다.
- ASAR 내부에 저장된 파일을 풀며 SHA-256 값이 있으면 검사한다. 링크와 외부 .unpacked 파일은 건너뛰고 오류를 알린다.
- Intel HEX는 연속된 주소 구간마다 시작 주소를 이름으로 한 .bin 파일을 만든다. 겹치는 레코드는 거부한다. 데이터 합계는 최대 64 MiB다.
- 저널 복구가 필요 없는 일반 EXT 볼륨에서 직접·간접 블록과 extent를 읽는다. 암호화, 인라인 데이터, bigalloc은 지원하지 않는다. CramFS는 리틀 엔디언, 4 KiB 페이지, 표준 블록 포인터만 지원한다.
- 파티션이 있는 이미지(512바이트 섹터의 MBR과 GPT, 논리 파티션 포함)는 partition-번호 폴더에 파티션별 파일을 보여준다. 모르는 파일 시스템은 partition-번호.img로 꺼낸다.
- 가상 디스크와 Android Sparse v1은 안의 파일을 보여준다. 모르는 파일 시스템이면 .raw 한 개로 풀며, 이때 출력 폴더에 가상 용량만큼 여유 공간이 필요하다. VHD 고정·동적, VDI 1.1, QCOW2 v2·v3, VMDK monolithicSparse의 독립형 기본 이미지를 지원한다. 부모 이미지, 암호화, 압축 클러스터, VHDX는 지원하지 않는다. 최대 2 TiB이며 블록 수와 조각 수도 제한한다.

## 빌드

Qt 6.12 (Widgets), CMake 3.25 이상, Ninja가 필요하다. Windows에서는 Qt의 MinGW 64-bit 키트를 설치한다.

| 명령 | 결과 |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`. Qt가 없는 PC에서도 바로 실행된다 |

리눅스와 맥에서는 `linux-debug`, `linux-dist`, `macos-release`처럼 앞에 OS 이름을 붙인다. 리눅스는 Ubuntu 24.04에서 테스트를 모두 통과했고, 맥은 아직 시험해 보지 않았다. `clang-debug`는 Windows에서 Clang으로 빌드한다.

프리셋은 설치된 Qt 중 가장 높은 버전과 그에 맞는 컴파일러를 자동으로 찾는다. Qt가 기본 위치(`C:/Qt`~`F:/Qt`, `~/Qt`)에 없으면 환경 변수 `QT_ROOT`에 Qt 폴더를 적는다. VSCode에서는 `CMake: Select Configure Preset`에서 프리셋을 고른다.

`build/debug`와 `build/release`에는 Qt DLL이 없으므로 VSCode에서 실행한다. 더블클릭으로 실행하려면 `build/dist`를 쓴다.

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
    Format/        압축 형식별 읽기와 쓰기
    Compress/      압축 방식
    Decompress/    압축 해제 방식
  Crypto/          암호화와 암호
  Stream/          바이트 입출력, 파일 접근, 체크섬
  Manager/         앱 전체가 함께 쓰는 서비스 (문자열 표)
  Util/            데이터 경로, 공용 도구
  System/          앱 전체 상수 (이름, 버전)와 설정
```

각 폴더와 `Core/` 안의 세 폴더는 `Inc`(헤더)와 `Src`(소스)로 나뉜다. 자세한 작업 규칙은 [AGENTS.md](../AGENTS.md)에 있다.

## 데이터

설정은 `%APPDATA%/NoAdZip`에 저장한다. 환경 변수 `NOADZIP_HOME`으로 바꿀 수 있다.

## 라이선스

NoAdZip은 [MIT 라이선스](../LICENSE)다. 회사든 개인이든 무료로 쓰고, 고치고, 다시 배포할 수 있다. 보증은 없다.

Qt(LGPL 3)를 비롯한 외부 코드는 각자의 라이선스를 따른다. cab의 Quantum 해제 코드는 LGPL 2.1이다. 다시 배포할 때는 `Licenses` 폴더를 함께 넣는다. 자세한 내용은 [THIRD_PARTY_NOTICES.txt](../Licenses/THIRD_PARTY_NOTICES.txt)에 있다.
