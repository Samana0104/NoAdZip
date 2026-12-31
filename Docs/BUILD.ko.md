# 빌드

[English](BUILD.md) | **한국어** | [README로 돌아가기](README.ko.md)

Qt 6.12 (Widgets), CMake 3.25 이상, Ninja가 필요하다. Windows에서는 Qt의 MinGW 64-bit 키트를 설치한다.

| 명령 | 결과 |
|---|---|
| `cmake --workflow --preset debug` | `build/debug/NoAdZip.exe` |
| `cmake --workflow --preset release` | `build/release/NoAdZip.exe` |
| `cmake --workflow --preset dist` | `build/dist`. Qt가 없는 PC에서도 바로 실행된다 |

리눅스와 맥에서는 `linux-debug`, `linux-dist`, `macos-release`처럼 앞에 OS 이름을 붙인다. 리눅스는 Ubuntu 24.04에서 테스트를 모두 통과했다. 맥은 GitHub Actions에서 빌드만 한다. 맥의 release와 dist는 인텔과 애플 실리콘에서 모두 실행되는 앱 하나를 만든다. `clang-debug`는 Windows에서 Clang으로 빌드한다.

프리셋은 설치된 Qt 중 가장 높은 버전과 그에 맞는 컴파일러를 자동으로 찾는다. Qt가 기본 위치(`C:/Qt`~`F:/Qt`, `~/Qt`)에 없으면 환경 변수 `QT_ROOT`에 Qt 폴더를 적는다. VSCode에서는 `CMake: Select Configure Preset`에서 프리셋을 고른다.

`build/debug`와 `build/release`에는 Qt DLL이 없으므로 VSCode에서 실행한다. 더블클릭으로 실행하려면 `build/dist`를 쓴다.

ARM64에서도 같은 프리셋을 쓴다. 리눅스는 Qt의 ARM64 키트가, Windows는 Qt의 MSVC ARM64 키트와 LLVM(PATH에 `clang++`), Visual Studio의 C++ 도구가 필요하다.

`main`에 푸시하면 모든 시스템용으로 빌드한다(`.github/workflows/build.yml`). `v0.1.0-alpha` 같은 태그를 푸시하면 결과 파일을 `.github/RELEASE_NOTES.md`의 글과 함께 Releases에 올린다.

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
