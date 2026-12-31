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

<p align="center"><img src="Images/formats-ko.svg" width="880" alt="NoAdZip이 여는 형식. zip, 7z, rar, tar, iso, alz, egg, exe, SQLite, 3D 모델, 음반, 게임 파일 등. 전체 목록은 FORMATS.ko.md에 있다."></p>

실행 파일(exe, dll, ELF, Mach-O)에서 아이콘, 문자열, 섹션을 꺼내고, SQLite 데이터베이스를 CSV로 풀 수도 있다. Unity, Unreal Engine, Godot, 닌텐도 DS, GameCube 같은 게임과 엔진의 파일도 연다. 문서(hwp, doc, xls, ppt, rtf)에서는 글, 그림, 시트, 매크로를 꺼낸다. 3D 모델(glTF, FBX, Blender, USD, STL 등)은 OBJ와 텍스처로 푼다. 무손실 음악(FLAC, ALAC, APE, WavPack 등)과 음반 이미지(cue, nrg, SACD)는 곡마다 파일로 나누고, 표지와 곡 정보도 꺼낸다.

모든 압축 방식을 외부 라이브러리 없이 이 저장소에서 직접 구현했다. 자세한 목록과 제한은 [FORMATS.ko.md](FORMATS.ko.md)에 있다.

## 빌드

```powershell
cmake --workflow --preset dist
```

Qt 6.12, CMake 3.25 이상, Ninja가 필요하다. 앱은 `build/dist`에 생긴다. 리눅스와 맥, 개발 방법은 [BUILD.ko.md](BUILD.ko.md)에 있다.

## 라이선스

[MIT](../LICENSE). Qt를 비롯한 외부 코드는 [각자의 라이선스](../Licenses/THIRD_PARTY_NOTICES.txt)를 따르고, cab의 Quantum 해제 코드는 LGPL 2.1이다. 다시 배포할 때는 `Licenses` 폴더를 함께 넣는다.
