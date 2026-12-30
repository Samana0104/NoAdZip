#pragma once

#include <QJsonObject>
#include <QString>

namespace NoAdZip
{

// config.json 전체. 처음 실행하면 기본값으로 파일을 만든다.
struct NAppConfig
{
    QString language = QStringLiteral("auto"); // auto | Res/Locale/*.csv 의 언어 코드 (ko-kr, en-us …)
    bool canOpenFolderAfterExtract = true;     // 압축을 푼 뒤 그 폴더를 탐색기로 연다

    static NAppConfig Load(const QString& file);
    [[nodiscard]] bool Save(const QString& file) const;

    [[nodiscard]] QJsonObject ToJson() const;
    static NAppConfig FromJson(const QJsonObject& object);
};

}
