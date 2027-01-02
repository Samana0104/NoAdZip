#include "NKeyRing.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MIN_KEY_SIZE = 8;
constexpr qsizetype MAX_KEY_SIZE = 64;
constexpr qsizetype MAX_LINES = 100'000;

}

NKeyRing NKeyRing::FromText(const QString& text, const QString& defaultName)
{
    NKeyRing ring;
    qsizetype lineCount = 0;
    for(const QStringView part : QStringView(text).split(QLatin1Char('\n')))
    {
        const QStringView line = part.trimmed();
        lineCount++;
        if(lineCount > MAX_LINES)
        {
            break;
        }
        if(line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('[')))
        {
            continue;
        }
        // Base64 can end with "=", so a key alone is tried first.
        std::optional<QByteArray> key = ReadKey(line.toString());
        QString name = defaultName;
        if(!key)
        {
            const qsizetype middle = line.indexOf(QLatin1Char('='));
            if(middle <= 0)
            {
                continue;
            }
            name = line.first(middle).trimmed().toString();
            key = ReadKey(line.sliced(middle + 1).toString());
        }
        if(key && !name.isEmpty())
        {
            ring.Add(name, *key);
        }
    }
    return ring;
}

QString NKeyRing::ToText() const
{
    QStringList lines;
    for(auto item = this->keys.cbegin(); item != this->keys.cend(); ++item)
    {
        // Backwards, so that reading the text gives the same order.
        for(auto key = item->crbegin(); key != item->crend(); ++key)
        {
            lines << QStringLiteral("%1 = %2").arg(item.key(), QString::fromLatin1(key->toHex()));
        }
    }
    std::ranges::stable_sort(lines, {}, [](const QString& line)
                             {
                                 return line.section(QLatin1Char(' '), 0, 0);
                             });
    const QString text = lines.isEmpty() ? QString() : lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
    return text;
}

std::optional<QByteArray> NKeyRing::ReadKey(const QString& text)
{
    QString digits = text.trimmed();
    if(digits.startsWith(QLatin1StringView("0x"), Qt::CaseInsensitive))
    {
        digits = digits.sliced(2);
    }
    const bool isHex = digits.size() % 2 == 0 && std::ranges::all_of(digits, [](QChar letter)
                                                                     {
                                                                         const char16_t code = letter.toLower().unicode();
                                                                         return (code >= u'0' && code <= u'9') || (code >= u'a' && code <= u'f');
                                                                     });
    QByteArray key;
    if(isHex)
    {
        key = QByteArray::fromHex(digits.toLatin1());
    }
    else if(const auto decoded = QByteArray::fromBase64Encoding(digits.toLatin1(), QByteArray::AbortOnBase64DecodingErrors); decoded && digits.size() % 4 == 0)
    {
        key = decoded.decoded;
    }
    const bool isKey = key.size() >= MIN_KEY_SIZE && key.size() <= MAX_KEY_SIZE;
    return isKey ? std::optional(key) : std::nullopt;
}

void NKeyRing::Add(const QString& name, const QByteArray& key)
{
    QList<QByteArray>& list = this->keys[name.toLower()];
    list.removeAll(key);
    list.prepend(key);
}

void NKeyRing::Add(const NKeyRing& other)
{
    for(auto item = other.keys.cbegin(); item != other.keys.cend(); ++item)
    {
        for(auto key = item->crbegin(); key != item->crend(); ++key)
        {
            Add(item.key(), *key);
        }
    }
}

QList<QByteArray> NKeyRing::GetKeys(const QString& name) const
{
    const QList<QByteArray> list = this->keys.value(name.toLower());
    return list;
}

bool NKeyRing::IsEmpty() const
{
    return this->keys.isEmpty();
}

}
