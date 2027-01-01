#include "NModelNames.h"

namespace NoAdZip
{

NModelNames::NModelNames(bool isPlain)
    : isPlain(isPlain)
{
}

QByteArray NModelNames::Add(const QString& name)
{
    constexpr char16_t LAST_PLAIN = 0x7F;
    QString cleaned;
    for(const QChar letter : name)
    {
        const bool isAllowed = letter.isLetterOrNumber() && (!this->isPlain || letter.unicode() <= LAST_PLAIN);
        cleaned += isAllowed ? letter : QLatin1Char('_');
    }
    if(cleaned.isEmpty() || cleaned.front().isNumber())
    {
        cleaned.prepend(QLatin1Char('_'));
    }
    const QByteArray start = cleaned.toUtf8();
    QByteArray unique = start;
    for(int number = 2; this->used.contains(unique.toLower()); number++)
    {
        unique = start + '_' + QByteArray::number(number);
    }
    this->used.insert(unique.toLower());
    return unique;
}

}
