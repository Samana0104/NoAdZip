#include "NAppConfig.h"

#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KEY_LANGUAGE{ "language" };
constexpr QLatin1StringView KEY_OPEN_FOLDER{ "openFolderAfterExtract" };

}

NAppConfig NAppConfig::Load(const QString& file)
{
    NAppConfig config;
    QFile configFile(file);
    if(configFile.open(QIODevice::ReadOnly))
    {
        const QJsonDocument document = QJsonDocument::fromJson(configFile.readAll());
        config = FromJson(document.object());
    }
    return config;
}

bool NAppConfig::Save(const QString& file) const
{
    QSaveFile configFile(file);
    if(!configFile.open(QIODevice::WriteOnly))
    {
        return false;
    }
    configFile.write(QJsonDocument(ToJson()).toJson(QJsonDocument::Indented));
    const bool isSaved = configFile.commit();
    return isSaved;
}

QJsonObject NAppConfig::ToJson() const
{
    return QJsonObject{
        { KEY_LANGUAGE, this->language },
        { KEY_OPEN_FOLDER, this->canOpenFolderAfterExtract },
    };
}

NAppConfig NAppConfig::FromJson(const QJsonObject& object)
{
    NAppConfig config;
    config.language = object.value(KEY_LANGUAGE).toString(config.language);
    config.canOpenFolderAfterExtract = object.value(KEY_OPEN_FOLDER).toBool(config.canOpenFolderAfterExtract);
    return config;
}

}
