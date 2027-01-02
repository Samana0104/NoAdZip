#pragma once

#include <QString>

namespace NoAdZip
{

// Location of the app data. Defaults to %APPDATA%/NoAdZip (the standard AppData location on macOS and Linux).
// Can be changed with the NOADZIP_HOME environment variable.
//
//   <root>/config.json            settings
//   <root>/keys.txt               keys of the user for games and consoles (NKeyRing). The app never makes this file.
//   <root>/ui.ini                 window size and position
class NAppPaths final
{
public:
    NAppPaths() = delete;

    static QString GetDataRoot();
    static QString GetConfigFile();
    static QString GetKeyFile();
    static QString GetUiSettingsFile();
};

}
