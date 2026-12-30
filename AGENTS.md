# NoAdZip

Qt Widgets 화면 + C++20 로직으로 만드는 압축 해제 프로그램. 화면은 Qt Designer, 코드는 VSCode에서 작업한다. Qt Quick(QML)은 쓰지 않는다.

## 구조

```
Src/main.cpp           시작점
Src/<주체>/Inc, Src    C++ 헤더와 소스. 주체는 App, Core, Manager, System, Ui, Util
Design/                Qt Designer 화면(*.ui)
CMake/                 Qt와 컴파일러를 찾는 툴체인 파일
Res/                   Icons, Locale, Style (실행 파일에 포함)
Licenses/              외부 코드의 라이선스 (배포 폴더에 복사)
Docs/                  README 번역본
```

- 새 파일은 `Src/<주체>/`, `Res/`에 두기만 하면 빌드에 포함된다. `Design/*.ui`는 `#include "ui_<이름>.h"`를 쓰는 소스가 있으면 포함된다.
- 새 주체가 필요하면 `Src/<주체>/Inc`, `Src/<주체>/Src`를 만든다. include는 폴더 없이 `#include "NArchiveHub.h"`로 쓴다.
- 의존 방향은 `System` ← `Util` ← `Manager` ← `Core` ← `Ui` ← `App`이다. `Ui` 아래 계층은 화면을 모른다.
- `Manager`에는 앱 전체가 함께 쓰는 싱글턴(`NSingleton` 상속)과 그 짝이 되는 클래스를 둔다. `NSingleton` 자체는 `Util`에 있다.
- `System`에는 앱 이름, 버전, 환경 변수 이름처럼 앱 전체가 쓰는 상수(`NDefine.h`)와 설정(`NAppConfig`)을 둔다. 다른 주체를 include하지 않는다.
- `Core`에는 압축에 관한 것만 둔다: 항목 정보, 형식별 백엔드, 작업 실행(`NArchiveHub`).

### 화면

- `Design/<클래스 이름>.ui`: 모양만 둔다. 시그널 연결과 동작은 `Src/Ui`의 같은 이름 클래스에서 한다.
- 목록은 `Src/Ui`의 모델 클래스로 넘긴다.
- 색, 여백, 모서리는 `Res/Style/app.qss`에서 정하고, 색은 그 파일 맨 위에 적힌 값만 쓴다. 직접 그리는 `NZipperBar`의 색만 소스에 있다.
- 아이콘은 `Res/Icons/*.svg`에 두고 `:/Res/Icons/open.svg`로 부른다. Qt가 그리지 못하는 SVG 기능(`clipPath`, `filter`)은 쓰지 않는다. `app.svg`를 바꾸면 실행 파일 아이콘 `app.ico`도 다시 만든다.
- 좁은 창 배치는 `NMainWindow::SetCompact`에서 정한다.
- 화면 문구를 직접 쓰지 않는다. `Res/Locale/*.csv`에 키를 넣고 `.ui`에는 키(`action.open`)를 그대로 적고, C++는 `Text("action.open")`로 부른다. 모든 언어 파일에 같은 키와 `%1` 자리표시자를 둔다. 번역하지 않을 글(단축키, 앱 이름)은 `.ui`에서 translatable을 끈다.

### 압축

- 새 형식은 `NArchiveBackend`를 구현해 `NApplication::RegisterBackends()`에서 등록한다. 화면은 `NArchiveHub`만 쓰고 백엔드를 직접 부르지 않는다.
- 백엔드의 `List`, `Extract`는 작업 스레드에서 실행된다. 화면을 건드리거나 예외를 밖으로 던지지 않는다.
- 압축 파일의 내용은 믿지 않는다. `../`, 절대 경로, 심볼릭 링크로 대상 폴더 밖에 쓰려는 항목은 풀지 않는다.
- `Extract`는 데이터를 쓰는 동안 진행 콜백을 자주 부르고, `false`가 돌아오면 바로 멈춘다.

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
