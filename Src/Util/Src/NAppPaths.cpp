#include "NAppPaths.h"
#include "NDefine.h"

#include <QDir>
#include <QStandardPaths>

namespace NoAdZip
{

QString NAppPaths::GetDataRoot()
{
    static const QString root = []
    {
        const QString env = qEnvironmentVariable(ENV_NOADZIP_HOME);
        const QString dataRoot = env.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : QDir::cleanPath(env);
        QDir().mkpath(dataRoot);
        return dataRoot;
    }();
    return root;
}

QString NAppPaths::GetConfigFile()
{
    const QString configFile = QDir(GetDataRoot()).filePath(QStringLiteral("config.json"));
    return configFile;
}

QString NAppPaths::GetKeyFile()
{
    const QString keyFile = QDir(GetDataRoot()).filePath(QStringLiteral("keys.txt"));
    return keyFile;
}

QString NAppPaths::GetUiSettingsFile()
{
    const QString uiSettingsFile = QDir(GetDataRoot()).filePath(QStringLiteral("ui.ini"));
    return uiSettingsFile;
}

}
