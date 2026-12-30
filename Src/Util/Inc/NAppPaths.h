#pragma once

#include <QString>

namespace NoAdZip
{

// 앱 데이터 위치. 기본은 %APPDATA%/NoAdZip (macOS/Linux 는 각 OS 의 AppData 위치),
// 환경 변수 NOADZIP_HOME 으로 바꿀 수 있다.
//
//   <root>/config.json            설정
//   <root>/ui.ini                 창 크기와 위치
class NAppPaths final
{
public:
    NAppPaths() = delete;

    static QString GetDataRoot();
    static QString GetConfigFile();
    static QString GetUiSettingsFile();
};

}
