# NoAdZip

[English](../README.md) | **한국어**

광고 없음. 요금 없음. 압축만.

Qt Widgets로 만드는 데스크톱 압축 해제 프로그램.

> 만드는 중: 앱의 뼈대만 있고, 아직 지원하는 압축 형식이 없다.

## 빌드

Qt 6.12 (Widgets), CMake, Ninja가 필요하다.

VSCode에서는 Qt 확장이 찾아 준 키트 `Qt-6.12.1-mingw_64-x86_64`를 `CMake: Select a Kit`에서 고르고 빌드한다. 터미널(PowerShell)에서는 아래처럼 한다. Qt를 `C:/Qt`가 아닌 곳에 설치했다면 경로를 바꾼다.

```powershell
$env:PATH = "C:/Qt/Tools/mingw1510_64/bin;C:/Qt/Tools/Ninja;C:/Qt/6.12.1/mingw_64/bin;$env:PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/mingw_64
cmake --build build
```

결과는 `build/NoAdZip.exe`다. 화면은 Qt Designer(`C:/Qt/6.12.1/mingw_64/bin/designer.exe`)에서 `Design/*.ui`를 열어 고친다.

### 배포

`-DCMAKE_BUILD_TYPE=Release`로 구성해 빌드한 뒤 `cmake --install build`를 실행한다. `build/dist` 폴더에 Qt DLL이 함께 들어 있어 Qt가 없는 PC에서도 실행된다.

## 폴더

```
Design/            Qt Designer 화면 (모양만)
Licenses/          외부 코드의 라이선스
Res/               언어별 문자열
Src/
  main.cpp         시작점
  App/             서비스 조립 (NApplication)
  Ui/              창과 모델
  Archive/         압축 형식별 백엔드와 작업 실행
  Core/            설정, 압축 항목
  Manager/         앱 전체가 함께 쓰는 서비스 (문자열 표)
  Util/            데이터 경로, 공용 도구
  System/          앱 전체 상수 (이름, 버전)
```

각 폴더는 `Inc`(헤더)와 `Src`(소스)로 나뉜다. 자세한 작업 규칙은 [AGENTS.md](../AGENTS.md)에 있다.

## 데이터

설정은 `%APPDATA%/NoAdZip`에 저장한다. 환경 변수 `NOADZIP_HOME`으로 바꿀 수 있다.
