#pragma once

#include <QLatin1StringView>

namespace NoAdZip
{

// 앱 이름. 데이터 폴더(%APPDATA%/NoAdZip)가 이 이름으로 정해진다.
inline constexpr QLatin1StringView APP_NAME{ "NoAdZip" };
inline constexpr QLatin1StringView APP_VERSION{ NOADZIP_VERSION };
inline constexpr QLatin1StringView APP_ICON{ ":/Res/Icons/app.svg" };
inline constexpr QLatin1StringView APP_STYLE{ ":/Res/Style/app.qss" };
inline constexpr const char* ENV_NOADZIP_HOME = "NOADZIP_HOME";

}
