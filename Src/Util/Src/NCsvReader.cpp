#include "NCsvReader.h"

#include <QFile>

namespace NoAdZip
{

QList<QStringList> NCsvReader::Parse(QStringView text)
{
    QList<QStringList> rows;
    QStringList row;
    QString field;
    bool inQuotes = false;
    bool fieldWasQuoted = false;

    auto endField = [&]
    {
        row << field;
        field.clear();
        fieldWasQuoted = false;
    };
    auto endRow = [&]
    {
        endField();
        const bool blank = row.size() == 1 && row.first().trimmed().isEmpty();
        if(!blank)
        {
            rows << row;
        }
        row.clear();
    };

    const qsizetype n = text.size();
    for(qsizetype i = 0; i < n; ++i)
    {
        const QChar c = text.at(i);
        if(inQuotes)
        {
            if(c == QLatin1Char('"'))
            {
                if(i + 1 < n && text.at(i + 1) == QLatin1Char('"'))
                {
                    field += QLatin1Char('"');
                    ++i;
                }
                else
                {
                    inQuotes = false;
                }
            }
            else
            {
                field += c;
            }
            continue;
        }
        if(c == QLatin1Char('"') && field.isEmpty() && !fieldWasQuoted)
        {
            inQuotes = true;
            fieldWasQuoted = true;
        }
        else if(c == QLatin1Char(','))
        {
            endField();
        }
        else if(c == QLatin1Char('\n'))
        {
            endRow();
        }
        else if(c == QLatin1Char('\r'))
        {
            // ignore the \r of \r\n
        }
        else if(c == QChar(0xFEFF) && i == 0)
        {
            // BOM
        }
        else
        {
            field += c;
        }
    }
    if(!field.isEmpty() || !row.isEmpty())
    {
        endRow();
    }
    return rows;
}

NCsvReadResult NCsvReader::ReadFile(const QString& path)
{
    NCsvReadResult result;
    QFile file(path);
    if(file.open(QIODevice::ReadOnly))
    {
        const QString text = QString::fromUtf8(file.readAll());
        result.rows = Parse(text);
        result.isOk = true;
    }
    else
    {
        result.error = file.errorString();
    }
    return result;
}

QString NCsvReader::Unescape(const QString& value)
{
    const QString unescaped = QString(value).replace(QLatin1StringView("\\n"), QLatin1StringView("\n"));
    return unescaped;
}

}
