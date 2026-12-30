#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace NoAdZip
{

struct NCsvReadResult
{
    bool isOk = false;
    QList<QStringList> rows;
    QString error;
};

// Reads CSV in the style of RFC 4180.
//  - Fields are separated by commas. Commas and line breaks are allowed inside "...", and "" is one quote
//  - UTF-8 (a BOM is allowed), lines end with \n or \r\n
//  - Empty lines are skipped
class NCsvReader final
{
public:
    NCsvReader() = delete;

    static QList<QStringList> Parse(QStringView text);
    [[nodiscard]] static NCsvReadResult ReadFile(const QString& path);

    // Turns \n written in a value into a real line break (to store multi-line text on one CSV line)
    static QString Unescape(const QString& value);
};

}
