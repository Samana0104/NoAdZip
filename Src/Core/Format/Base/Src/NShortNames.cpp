#include "NShortNames.h"

#include "NArchiveError.h"

namespace NoAdZip
{

QByteArray NShortNames::NName::GetText() const
{
    const QByteArray base = this->letters.left(BASE_SIZE).trimmed();
    const QByteArray end = this->letters.mid(BASE_SIZE).trimmed();
    return end.isEmpty() ? base : base + '.' + end;
}

QByteArray NShortNames::Clean(const QString& text, qsizetype size)
{
    QByteArray result;
    for(const QChar letter : text.toUpper())
    {
        const bool isAllowed = (letter >= QLatin1Char('A') && letter <= QLatin1Char('Z')) || (letter >= QLatin1Char('0') && letter <= QLatin1Char('9')) || QLatin1StringView("$%'-_@~`!(){}^#&").contains(letter);
        if(letter != QLatin1Char(' ') && letter != QLatin1Char('.') && result.size() < size)
        {
            result += isAllowed ? letter.toLatin1() : '_';
        }
    }
    return result;
}

NShortNames::NName NShortNames::Add(const QString& name)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QByteArray base = Clean(dot > 0 ? name.left(dot) : name, BASE_SIZE);
    const QByteArray end = dot > 0 ? Clean(name.mid(dot + 1), NAME_SIZE - BASE_SIZE) : QByteArray();
    NName result;
    result.letters = base.leftJustified(BASE_SIZE) + end.leftJustified(NAME_SIZE - BASE_SIZE);
    result.isSame = QString::fromLatin1(end.isEmpty() ? base : base + '.' + end) == name && !base.isEmpty() && !this->used.contains(result.letters);
    while(!result.isSame && (this->used.contains(result.letters) || !result.letters.contains('~')))
    {
        constexpr qsizetype KEPT_LETTERS = 6;
        constexpr int MAX_NUMBER = 999999;
        const int number = ++this->numbers[base.left(KEPT_LETTERS) + end];
        if(number > MAX_NUMBER)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const QByteArray digits = '~' + QByteArray::number(number);
        result.letters = (base.left(std::min(KEPT_LETTERS, BASE_SIZE - digits.size())) + digits).leftJustified(BASE_SIZE) + end.leftJustified(NAME_SIZE - BASE_SIZE);
    }
    this->used.insert(result.letters);
    return result;
}

QByteArray NShortNames::AddText(const QString& name)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QByteArray base = Clean(dot > 0 ? name.left(dot) : name, BASE_SIZE);
    const QByteArray end = dot > 0 ? Clean(name.mid(dot + 1), NAME_SIZE - BASE_SIZE) : QByteArray();
    const NName upper{ base.leftJustified(BASE_SIZE) + end.leftJustified(NAME_SIZE - BASE_SIZE) };
    const bool isShort = QString::fromLatin1(upper.GetText()) == name.toUpper() && !base.isEmpty() && !this->used.contains(upper.letters);
    QByteArray text;
    if(isShort)
    {
        this->used.insert(upper.letters);
        text = name.toLatin1();
    }
    else
    {
        text = Add(name).GetText();
    }
    return text;
}

}
