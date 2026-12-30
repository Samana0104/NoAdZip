#pragma once

#include <QLatin1StringView>

namespace NoAdZip
{

// App name. It also decides the data folder (%APPDATA%/NoAdZip).
inline constexpr QLatin1StringView APP_NAME{ "NoAdZip" };
inline constexpr QLatin1StringView APP_VERSION{ NOADZIP_VERSION };
inline constexpr QLatin1StringView APP_ICON{ ":/Res/Icons/app.svg" };
inline constexpr QLatin1StringView APP_STYLE{ ":/Res/Style/app.qss" };
inline constexpr const char* ENV_NOADZIP_HOME = "NOADZIP_HOME";

}
