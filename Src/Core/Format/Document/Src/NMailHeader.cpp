#include "NMailHeader.h"

#include "NMailText.h"

namespace NoAdZip
{

NMailHeader::NMailHeader(const QByteArray& data)
{
    qsizetype position = 0;
    while(position < data.size())
    {
        const qsizetype end = data.indexOf('\n', position);
        QByteArray line = data.mid(position, end < 0 ? -1 : end - position);
        position = end < 0 ? data.size() : end + 1;
        line = line.endsWith('\r') ? line.chopped(1) : line;
        if(line.isEmpty())
        {
            break;
        }
        const qsizetype colon = line.indexOf(':');
        const bool isMore = line.startsWith(' ') || line.startsWith('\t');
        if(isMore && !this->lines.empty())
        {
            this->lines.back().value += ' ' + line.trimmed();
        }
        else if(colon > 0)
        {
            this->lines.push_back({ line.left(colon).trimmed(), line.mid(colon + 1).trimmed() });
        }
    }
    this->size = position;
}

bool NMailHeader::IsMail(const QByteArray& data)
{
    static const QList<QByteArray> SURE_NAMES{ "from", "received", "mime-version", "message-id", "return-path", "delivered-to", "x-mozilla-status" };
    static const QList<QByteArray> OTHER_NAMES{ "to", "subject", "date", "content-type", "reply-to", "cc" };
    int sureCount = 0;
    int otherCount = 0;
    bool isFirst = true;
    qsizetype position = 0;
    while(position < data.size())
    {
        const qsizetype end = data.indexOf('\n', position);
        if(end < 0)
        {
            break; // may be cut
        }
        const QByteArray line = data.mid(position, end - position);
        position = end + 1;
        const bool isMore = !isFirst && (line.startsWith(' ') || line.startsWith('\t'));
        if(line.trimmed().isEmpty())
        {
            break;
        }
        const qsizetype colon = line.indexOf(':');
        const QByteArray name = line.left(std::max<qsizetype>(colon, 0));
        const bool isName = !name.isEmpty() && std::ranges::all_of(name, [](char letter)
                                                                   {
                                                                       return letter > ' ' && letter <= '~';
                                                                   });
        if(!isMore && !isName)
        {
            return false;
        }
        sureCount += !isMore && SURE_NAMES.contains(name.toLower()) ? 1 : 0;
        otherCount += !isMore && OTHER_NAMES.contains(name.toLower()) ? 1 : 0;
        isFirst = false;
    }
    return sureCount > 0 && sureCount + otherCount > 1;
}

qsizetype NMailHeader::GetSize() const
{
    return this->size;
}

QByteArray NMailHeader::Get(const QByteArray& name) const
{
    const auto line = std::ranges::find(this->lines, name.toLower(), [](const NLine& candidate)
                                        {
                                            return candidate.name.toLower();
                                        });
    return line == this->lines.end() ? QByteArray() : line->value;
}

QString NMailHeader::GetText(const QByteArray& name) const
{
    const QString text = NMailText::DecodeHeader(Get(name));
    return text;
}

NMailHeader::NField NMailHeader::GetField(const QByteArray& name) const
{
    struct NSetting
    {
        QByteArray value;
        QByteArray charset;
    };
    const QByteArray line = Get(name);
    QMap<QByteArray, NSetting> settings;
    QList<QByteArray> parts;
    QByteArray part;
    bool isQuoted = false;
    for(qsizetype index = 0; index < line.size(); index++)
    {
        const char letter = line.at(index);
        if(isQuoted && letter == '\\' && index + 1 < line.size())
        {
            index++;
            part += line.at(index);
        }
        else if(letter == '"')
        {
            isQuoted = !isQuoted;
        }
        else if(letter == ';' && !isQuoted)
        {
            parts.push_back(std::exchange(part, {}));
        }
        else
        {
            part += letter;
        }
    }
    parts.push_back(part);

    NField field;
    field.value = parts.takeFirst().trimmed().toLower();
    for(const QByteArray& item : parts)
    {
        const qsizetype equal = item.indexOf('=');
        if(equal <= 0)
        {
            continue;
        }
        // Long values are split into name*0, name*1, and so on. A star at the end stands for utf-8'ko'%EA%B0%80.
        QByteArray key = item.left(equal).trimmed().toLower();
        QByteArray value = item.mid(equal + 1).trimmed();
        const bool isCoded = key.endsWith('*');
        key = isCoded ? key.chopped(1) : key;
        const qsizetype star = key.indexOf('*');
        const bool isFirst = star < 0 || key.mid(star) == "*0";
        NSetting& setting = settings[star < 0 ? key : key.left(star)];
        if(isCoded)
        {
            const qsizetype quote = isFirst ? value.indexOf('\'') : -1;
            const qsizetype secondQuote = quote < 0 ? -1 : value.indexOf('\'', quote + 1);
            if(secondQuote >= 0)
            {
                setting.charset = value.left(quote);
                value = value.mid(secondQuote + 1);
            }
            value = NMailText::DecodeQuoted(value, '%');
        }
        setting.value += value;
    }
    for(const auto& [key, setting] : settings.asKeyValueRange())
    {
        field.settings.insert(key, setting.charset.isEmpty() ? NMailText::DecodeHeader(setting.value) : NMailText::Decode(setting.value, setting.charset));
    }
    return field;
}

QString NMailHeader::ToText() const
{
    QString text;
    for(const NLine& line : this->lines)
    {
        text += QString::fromLatin1(line.name) + QStringLiteral(": ") + NMailText::DecodeHeader(line.value) + QLatin1Char('\n');
    }
    return text;
}

}
