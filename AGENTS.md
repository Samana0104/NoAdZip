# NoAdZip

Qt Widgets 화면 + C++20 로직으로 만드는 압축 프로그램. 압축 방식은 외부 라이브러리 없이 직접 구현한다. 화면은 Qt Designer, 코드는 VSCode에서 작업한다. Qt Quick(QML)은 쓰지 않는다.

## 구조

```
Src/main.cpp           시작점
Src/<주체>/Inc, Src    C++ 헤더와 소스. 주체는 아래 의존 방향 참고
Src/Core/Archive/      작업 실행과 형식 목록. 역시 Inc, Src로 나뉜다
Src/Core/Crypto/       암호화와 암호. 역시 Inc, Src로 나뉜다
Src/Core/<주체>/<분류>/ Format, Compress, Decompress는 특성별 폴더로 한 번 더 나뉘고, 그 안에 Inc, Src가 있다
Fuzz/                  퍼저(Targets)와 시작 입력을 만드는 도구(NSeedMaker)
Tests/                 테스트(Suites), 도구(Common), 시험용 압축 파일(Data). 저장소에는 올리지 않는다
Design/                Qt Designer 화면(*.ui)
CMake/                 Qt와 컴파일러를 찾는 툴체인 파일
Res/                   Data, Icons, Locale, Style (실행 파일에 포함)
Licenses/              외부 코드의 라이선스 (배포 폴더에 복사)
.github/               모든 OS용 빌드와 배포(workflows), 배포 글(RELEASE_NOTES.md)
Docs/                  README 번역본, 지원 형식과 빌드 설명, README 그림(Images)
```

- 새 파일은 `Src/<주체>/`, `Src/Core/<주체>/<분류>/`, `Res/`에 두기만 하면 빌드에 포함된다. `Design/*.ui`는 `#include "ui_<이름>.h"`를 쓰는 소스가 있으면 포함된다.
- 새 주체나 분류가 필요하면 그 폴더에 `Inc`와 `Src`를 만든다. 헤더 이름은 폴더가 달라도 겹치면 안 된다. include는 폴더 없이 `#include "NArchiveHub.h"`로 쓴다.
- 의존 방향은 `System` ← `Util` ← `Manager` ← `Stream` ← `Core/Crypto` ← `Core/Decompress` ← `Core/Compress` ← `Core/Format` ← `Core/Archive` ← `Worker` ← `Ui` ← `App`이다. `Ui` 아래 계층은 화면을 모르고, 정적 라이브러리 `NoAdZipEngine`으로 묶여 앱과 테스트가 함께 쓴다.
- `Manager`에는 앱 전체가 함께 쓰는 싱글턴(`NSingleton` 상속)과 그 짝이 되는 클래스를 둔다. `NSingleton` 자체는 `Util`에 있다.
- `System`에는 앱 이름, 버전, 환경 변수 이름처럼 앱 전체가 쓰는 상수(`NDefine.h`)와 설정(`NAppConfig`)을 둔다. 다른 주체를 include하지 않는다.
- `Stream`에는 바이트 입출력(`NByteSource`, `NByteSink`), 파일 읽기(`NFileReader`), 체크섬, 오류(`NArchiveError`)를 둔다.
- `Core/Decompress`, `Core/Compress`, `Core/Crypto`에는 형식과 관계없는 알고리즘을 둔다. `Core/Format`에는 압축 파일의 구조를 읽고 쓰는 코드를 둔다.
- `Compress`와 `Decompress`의 분류는 압축 방식의 계열이고, 짝이 되는 방식은 양쪽에서 같은 이름의 폴더에 둔다. 여러 분류가 함께 쓰는 것은 `Base`에 둔다.

| 분류 | `Decompress`, `Compress`에 두는 것 |
|---|---|
| Base | 창(`NWindowDecoder`), 허프만 표, 비트 쓰기, 블록 나누기 |
| Filter | 압축 전에 데이터를 바꾸는 것(BCJ, Delta) |
| Lz | Deflate, LZ4, LZO, LZFSE, Brotli, AZO, ADC |
| Lzma, Zstd, Bzip2, Ppmd, Zpaq, Rar, Ace | 이름 그대로 |
| Windows | LZX, LZMS, LZNT1, XPRESS, Quantum, MSZIP |
| Old | zip, arj, arc, lzh 등의 옛 방식 |
| Oodle | 게임에서 쓰는 Kraken, Mermaid, Selkie, Leviathan (푸는 쪽만) |
| Sound, Model, Cd, Game, Image | 소리, 3D 모델, CD 이미지, 게임, 그림에서만 쓰는 방식 |
| Single | gz, xz처럼 파일 하나를 압축하는 형식을 골라 주는 것 |

- `Format`의 분류는 파일의 종류다. 여러 분류가 함께 쓰는 것은 `Base`에 둔다. 분류끼리는 한쪽으로만 의존한다. `General`의 zip만 예외로, 안에 문서나 3D 모델이 들어 있어서 `Document`, `Model`과 서로 쓴다.

| 분류 | `Format`에 두는 것 |
|---|---|
| Base | 형식의 인터페이스(`NArchiveFormat`, `NArchiveReader`, `NArchiveWriter`)와 공용 도구 |
| General | zip, 7z, rar, tar, alz, egg, zpaq, 파일 하나짜리(gz 등) |
| Old | ace, arj, lzh, arc, zoo 등 옛 형식 |
| Windows, Unix | cab, msi, nsis, wim, chm / ar, cpio, rpm, squashfs, xar |
| Disk, FileSystem | iso, dmg, 가상 디스크, 파티션 / NTFS, APFS, ext 등 |
| Program, Database, Document | 실행 파일과 asar, hex, 펌웨어 / SQLite / 오피스 문서와 hwp, pdf, 메일, 전자책, 웹 글꼴 |
| Model, Sound, Cd | 3D 모델 / 음악 파일 / CD와 음반 이미지 |
| Video | 영상 파일. 코덱은 풀지 않고 트랙으로 나누며, `NVideoParts`가 원본대로 되돌릴 배치표(`layout.nazv`)를 만든다 |
| Game, Console | PC 게임 / 게임기 |

- `Core/Archive`에는 작업 실행(`NArchiveHub`), 디스크에 쓰기(`NExtractor`), 압축할 파일 모으기(`NPackCollector`), 형식 목록(`NFormatRegistry`)을 둔다.
- `Worker`에는 압축 파일을 읽는 작업 프로세스와, 앱에서 그 프로세스를 부르는 `NArchiveClient`를 둔다. 스레드가 아니라 따로 띄우는 프로세스다.

### 화면

- `Design/<클래스 이름>.ui`: 모양만 둔다. 시그널 연결과 동작은 `Src/Ui`의 같은 이름 클래스에서 한다.
- 목록은 `Src/Ui`의 모델 클래스로 넘긴다.
- 색, 여백, 모서리는 `Res/Style/app.qss`에서 정하고, 색은 그 파일 맨 위에 적힌 값만 쓴다. 직접 그리는 `NZipperBar`의 색만 소스에 있다.
- 아이콘은 `Res/Icons/*.svg`에 두고 `:/Res/Icons/open.svg`로 부른다. Qt가 그리지 못하는 SVG 기능(`clipPath`, `filter`)은 쓰지 않는다. `app.svg`를 바꾸면 실행 파일 아이콘 `app.ico`도 다시 만든다.
- 좁은 창 배치는 `NMainWindow::SetCompact`에서 정한다.
- 화면 문구를 직접 쓰지 않는다. `Res/Locale/*.csv`에 키를 넣고 `.ui`에는 키(`action.open`)를 그대로 적고, C++는 `Text("action.open")`로 부른다. 모든 언어 파일에 같은 키와 `%1` 자리표시자를 둔다. 번역하지 않을 글(단축키, 앱 이름)은 `.ui`에서 translatable을 끈다.

### 압축

- 새 형식은 `NArchiveFormat`과 `NArchiveReader`를, 압축 만들기는 `NArchiveWriter`를 구현해 `NFormatRegistry::Register`에 넣는다. 파일 내용으로 형식을 고르며 먼저 맞는 것이 이긴다. 화면은 `NArchiveClient`만 쓴다.
- 여는 형식은 모두 만들 수도 있게 한다. 만들 수 없는 형식과 이유는 `Docs/FORMATS.ko.md`에 적는다.
- 파일을 넣는 칸은 `NArchiveWriter::GetSlots`가 `NPackSlot`으로 알려 준다. 칸의 이름은 `Res/Locale/*.csv`의 `slot.<키>`이고, 파일은 `patterns`를 보고 `NSlotFiller`가 나눈다. 우리가 푼 폴더를 그대로 넣으면 다시 만들어지도록 푼 파일의 이름을 `patterns`에 넣는다.
- 만드는 쪽은 `NPackInput`으로만 파일을 읽고 `NFileWriter`로만 쓴다. 진행률과 취소가 여기에 달려 있다. 3D 모델은 `NModelWriter`, 음악은 `NSoundInput`처럼 이미 있는 부모와 입력 클래스를 쓴다. 소리의 일부를 버리는 방식은 `NWavePacker`로 묶음마다 나눠 압축한다.
- 넣는 파일도 믿지 않는다. 만들기도 작업 프로세스에서 하며, 만든 파일은 우리 읽기 코드와 다른 프로그램 양쪽으로 풀어서 확인한다.
- 압축 파일은 앱이 직접 읽지 않는다. `NArchiveClient`가 같은 실행 파일을 `--archive-worker`로 다시 띄우고, 그 프로세스(`NArchiveWorker`)가 `NArchiveHub`로 작업 하나를 하고 끝난다. 작업 프로세스가 죽으면 앱은 오류만 보여 준다.
- 작업 프로세스는 압축 파일을 읽기 전에 `NWorkerSandbox`로 자기 권한을 줄인다. 읽기 쪽 코드에서 다른 프로그램을 실행하거나 네트워크를 쓰거나 대상 폴더 밖에 쓰면 실패한다. OS마다 막는 범위는 그 헤더에 적혀 있다.
- 작업 프로세스가 보낸 메시지(`NWorkerMessage`)도 믿지 않는다. `NArchiveEntry`에 필드를 넣으면 거기에도 넣는다. 작업 프로세스의 표준 출력에는 메시지만 쓴다.
- 읽기 쪽(`Format` 이하)은 작업 스레드에서 실행된다. 실패는 `NArchiveError`를 던져 알리고, `NArchiveHub`가 잡아서 문구로 바꾼다. 허브 밖으로 예외를 내보내지 않는다.
- 새 압축 해제 방식이나 형식을 넣으면 `Fuzz/Targets`에 퍼저도 만든다. 파일 하나가 퍼저 하나다.
- 퍼저가 찾은 오류는 고치기 전에 `Fuzz/Keep.sh`로 입력을 `Fuzz/Regressions/<퍼저>/`에 남긴다. 이름에는 무엇이 잘못됐는지 적는다.
- 헤더의 체크섬 검사는 `IS_FUZZING`일 때 건너뛴다. 그러지 않으면 퍼저가 헤더를 지나가지 못한다.
- 새 압축 해제 방식은 `NByteSource`로 만든다. 앞의 결과를 참조하는 방식은 `NWindowDecoder`를 상속한다. 새 압축 방식은 `NBlockEncoder`를 구현하고 `Encode`에서 처리한 크기를 `Advance`로 알린다. 진행률과 취소가 여기에 달려 있다.
- 병렬 처리: `NExtractor`는 서로 독립된 묶음(`ReadGroup`)을 여러 스레드에서 푼다. 한 묶음 안에서 나눌 수 있으면 `NBlockSource`를 쓴다. 압축은 `NOrderedPool`이 블록을 나눠 처리하고 순서대로 쓴다.
- 게임과 게임기의 키는 코드, 문서, 테스트에 넣지 않는다. 키가 필요한 형식은 `NFileReader::GetKeys(이름)`으로 사용자가 넣은 키(`NKeyRing`)를 받고, 없거나 틀리면 `KEY_NEEDED`, `WRONG_KEY` 오류로 알린다. 이름은 `Docs/FORMATS.ko.md`의 표에 적는다.
- 압축 파일의 내용은 믿지 않는다. 크기와 위치는 쓰기 전에 검사하고, 헤더에 적힌 크기만 보고 큰 메모리를 잡지 않는다.
- 디스크에는 `NExtractor`만 쓴다. `../`, 절대 경로, 심볼릭 링크로 대상 폴더 밖에 쓰려는 항목은 풀지 않는다. 있던 파일은 덮어쓰지 않는다.
- 외부 코드를 참고해 옮겼으면 `Licenses/THIRD_PARTY_NOTICES.txt`에 적는다. unrar 소스는 라이선스 때문에 참고하지 않는다.

### 테스트

- `ctest --preset debug`로 실행한다. `Tests/Suites/*.cpp`는 파일 하나가 실행 파일 하나다.
- 메모리 오류는 `linux-asan`, 데이터 레이스는 `linux-tsan` 프리셋으로 찾는다. `linux-tsan`에 필요한 Qt는 `Docs/BUILD.ko.md`에 있다. Qt를 통째로 무시하는 TSan 억제 규칙은 쓰지 않는다. Qt 스레드에서 도는 우리 코드의 레이스까지 가려진다.
- 새 형식을 넣으면 다른 프로그램으로 만든 작은 압축 파일을 `Tests/Data`에 두고 `fixtures.csv`에 `파일;암호;다이제스트`를 적는다. 다이제스트는 `NFileTree::GetDigest`와 같고, 그 파일을 푼 다른 프로그램의 결과와 비교해서 정한다.
- `Tests/Data`의 파일은 손상 시험(`NDamageTest`)에도 자동으로 쓰인다.

### 지킬 것

- UI 스레드를 동기 대기나 긴 작업으로 막지 않는다.
- 시험 실행은 환경 변수 `NOADZIP_HOME`으로 다른 데이터 폴더를 지정해서 한다.

## 빌드

```powershell
cmake --workflow --preset debug     # build/debug
cmake --workflow --preset release   # build/release
cmake --workflow --preset dist      # build/dist (Qt DLL 포함, 바로 실행 가능)
```

- 구성과 빌드를 한 번에 한다. 코드만 고쳤으면 `cmake --build --preset debug`로 빌드만 한다.
- 리눅스는 `linux-debug`, `linux-release`, `linux-dist`, 맥은 `macos-debug`, `macos-release`, `macos-dist`를 그 OS에서 실행한다. `clang-debug`는 Windows에서 Clang으로 빌드한다.
- `CMake/QtKit.cmake`가 설치된 Qt 중 가장 높은 버전과 그 Qt에 맞는 컴파일러를 찾는다. 프리셋에 경로나 버전을 적지 않는다. Qt가 `C:/Qt`~`F:/Qt`, `~/Qt`가 아닌 곳에 있으면 환경 변수 `QT_ROOT`로 알려 준다.
- 고른 Qt는 빌드 폴더에 저장된다. Qt를 새로 설치했으면 `cmake --fresh --preset debug`로 다시 찾는다.

## C++ 스타일

C++20까지 사용한다. concepts(템플릿 제약), `std::format` 등을 활용한다.

### 이름

| 대상 | 규칙 | 예 |
|---|---|---|
| 네임스페이스 | 필요하면 `NoAdZip`으로 통합 | `namespace NoAdZip` |
| 클래스, 구조체 | `N` + PascalCase | `NArchiveEntry` |
| 클래스 파일 | 클래스 이름과 동일 | `NArchiveHub.h`, `NArchiveHub.cpp` |
| 함수 | PascalCase | `GetXPos()` |
| 이벤트 함수 | `On` + PascalCase | `OnSignalLost()` |
| 변수, 멤버 변수 | camelCase, 접두사 없음 | `xPos` |
| bool | `is`, `has`, `can`으로 시작 | `isRunning` |
| 상수 | 대문자 SNAKE_CASE | `MAX_RETRY_COUNT` |
| 열거형 | `enum class`, 타입은 `N` + PascalCase, 값은 대문자 SNAKE_CASE | `NJobState::EXTRACTING` |

- Qt 시그널은 예외로 camelCase를 쓴다(`archiveOpened`).
- Qt가 정한 이름을 재정의하는 함수(`rowCount`, `data` 등)는 그대로 두고 `override`를 붙인다.
- `GetMessage`, `SendMessage`처럼 Windows API 매크로와 겹치는 함수 이름은 피한다.

### 하지 말 것

- `new`/`delete` 직접 사용. 스마트 포인터를 쓴다. 단, Qt 객체(QObject 계열)는 부모를 지정해 `new`로 만들고 해제는 Qt에 맡긴다(예: `new QTimer(this)`). 부모가 있는 Qt 객체를 스마트 포인터로 중복 관리하지 않는다.
- mutex의 `lock()`/`unlock()` 직접 호출. 중괄호로 범위를 정하고 그 안에 `std::scoped_lock`을 선언한다.
- `NULL`. `nullptr`을 쓴다.
- 매크로 함수. `inline` 함수를 쓴다.
- 의미를 알기 어려운 숫자를 코드에 그대로 쓰기. 이름 있는 상수로 뺀다. 인덱스처럼 바로 이해되는 숫자는 괜찮다.
- `return`에서 함수를 바로 호출하기(`return GetValue();`). 결과를 이름 있는 변수에 받은 뒤 그 변수를 반환한다. `if`나 `case`마다 변수를 따로 만들게 되면, 변수 하나를 위에 선언해 함께 쓰고 끝에서 한 번 반환한다. `QString()` 같은 생성자와 `QStringLiteral` 같은 리터럴은 괜찮다.
- `auto` 남발. 타입을 누가 봐도 알 수 있을 때만 쓴다(예: `for (const auto& value : values)`).

### 할 것

- 변하지 않는 변수와 파라미터에는 `const`를 붙인다.
- 상수는 매크로보다 `const`, 가능하면 `constexpr`로 선언한다.
- 헤더에는 그 헤더에 필요한 것만 include하고, 나머지는 소스 파일에서 include한다(상호 참조 방지).
- C++ 표준 헤더(`<optional>` 등)는 파일에서 include하지 않는다. `Src/CMakeLists.txt`의 `target_precompile_headers` 목록에 넣는다.
- 부모 클래스에는 가상 소멸자를 둔다.
- 상속하지 않을 클래스에는 `final`을 붙인다.
- 필요 없는 복사 생성자와 복사 대입은 `= delete`로 막는다.
- `[[nodiscard]]`, `[[maybe_unused]]` 등 상황에 맞는 애트리뷰트를 붙인다.
- 고정 크기 배열은 `std::array`를 쓴다.
- 자원은 RAII로 관리한다.

### 형식

들여쓰기는 공백 4칸, 여는 중괄호는 다음 줄에 둔다. `if(isReady)`처럼 제어문과 괄호 사이를 띄우지 않고, 본문이 한 줄이어도 중괄호를 쓴다. 형식은 `.clang-format`에 있다. 주석, CMake 메시지, 프리셋 이름은 영어로 쓴다.

```cpp
void NChatHistory::AddMessage(const NChatMessage& message)
{
    {
        const std::scoped_lock lock(historyMutex);
        messages.push_back(message);
    }

    OnMessageAdded();
}
```
