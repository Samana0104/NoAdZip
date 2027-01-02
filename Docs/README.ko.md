<p align="center"><img src="../Res/Icons/app.svg" width="96" alt=""></p>
<h1 align="center">NoAdZip</h1>
<p align="center">광고 없음. 요금 없음. 압축만.</p>
<p align="center"><a href="../README.md">English</a> | <b>한국어</b></p>

<p align="center"><img src="Images/window-ko.png" width="660" alt="7z 압축 파일의 목록을 보여주는 NoAdZip 창"></p>

NoAdZip은 상업용이 아니다. 개인이 쓰든 회사에서 쓰든 완전히 무료이고, 허락받을 필요도 없다.

> 만드는 중: 압축 파일을 열고 풀 수 있다. 압축하는 코드도 있지만 아직 화면에 버튼이 없다.

## 내려받기

[Releases](https://github.com/Samana0104/NoAdZip/releases)에서 알파 버전을 받는다. Windows, macOS, Ubuntu용이 있고 x64와 ARM64를 모두 지원한다.

## 지원 형식

<p align="center"><picture>
  <source media="(prefers-color-scheme: dark)" srcset="Images/formats-ko-dark.svg">
  <img src="Images/formats-ko.svg" width="840" alt="풀기와 압축: zip, 7z, tar, alz, egg 같은 압축 파일, 설치 파일, 디스크 이미지, 가상 디스크, 파일 시스템, 문서, 데이터, 3D 모델, 영상, 음악, CD, 게임, 옛 형식. 풀기만: rar, 일부 음악의 표지와 곡 정보, 실행 파일, 아웃룩 데이터 파일, 설치 파일, msp, xip, BitLocker 디스크와 일부 게임 파일. 전체 목록은 FORMATS.ko.md에 있다.">
</picture></p>

그림에는 확장자가 여럿이면 대표적인 것만 적었다. 전체 확장자와 제한은 [FORMATS.ko.md](FORMATS.ko.md)에 있다.

- **풀기**: 압축 파일이 아니어도 안에 든 것을 꺼낸다. 3D 모델은 OBJ와 텍스처로, SQLite는 CSV로, 음반은 곡마다 파일로, 영상은 화면·소리·자막 트랙으로, 메일함은 메일마다 파일로, 실행 파일은 아이콘과 섹션으로 나눈다.
- **압축**: 그 반대로 파일을 모아 하나로 묶는다. 이미지 여러 장으로 영상도 만든다. 영상의 코덱을 바꾸지는 않는다. 아직 코드만 있고 앱에는 버튼이 없다.

모든 압축 방식을 외부 라이브러리 없이 이 저장소에서 직접 구현했다.

암호화된 게임과 게임기 파일은 그 키가 있어야 열린다. 앱에는 키가 들어 있지 않다. 가지고 있는 키를 넣는 방법은 [FORMATS.ko.md](FORMATS.ko.md#게임의-키)에 있다.

## 빌드

```powershell
cmake --workflow --preset dist
```

Qt 6.12, CMake 3.25 이상, Ninja가 필요하다. 앱은 `build/dist`에 생긴다. 리눅스와 맥, 개발 방법은 [BUILD.ko.md](BUILD.ko.md)에 있다.

## 라이선스

[MIT](../LICENSE). Qt를 비롯한 외부 코드는 [각자의 라이선스](../Licenses/THIRD_PARTY_NOTICES.txt)를 따르고, cab의 Quantum 해제 코드는 LGPL 2.1이다. 다시 배포할 때는 `Licenses` 폴더를 함께 넣는다.
