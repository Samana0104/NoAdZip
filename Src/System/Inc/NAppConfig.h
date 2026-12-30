#pragma once

#include <QJsonObject>
#include <QString>

namespace NoAdZip
{

// Contents of config.json. The file is created with default values on the first run.
struct NAppConfig
{
    QString language = QStringLiteral("auto"); // auto, or a language code from Res/Locale/*.csv (ko-kr, en-us, ...)
    bool canOpenFolderAfterExtract = true;     // open the target folder in the file manager after extraction

    static NAppConfig Load(const QString& file);
    [[nodiscard]] bool Save(const QString& file) const;

    [[nodiscard]] QJsonObject ToJson() const;
    static NAppConfig FromJson(const QJsonObject& object);
};

}
