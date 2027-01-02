#include "NUniquePaths.h"

namespace NoAdZip
{

QString NUniquePaths::Make(const QString& path)
{
    const qsizetype dot = path.lastIndexOf(QLatin1Char('.'));
    const bool hasSuffix = dot > path.lastIndexOf(QLatin1Char('/')) + 1;
    const qsizetype end = hasSuffix ? dot : path.size();
    QString unique = path;
    const auto start = this->used.constFind(path.toLower());
    int number = start == this->used.constEnd() ? 1 : *start;
    while(this->used.contains(unique.toLower()))
    {
        number++;
        unique = path.left(end) + QStringLiteral("-%1").arg(number) + path.mid(end);
    }
    this->used.insert(unique.toLower(), 1);
    this->used.insert(path.toLower(), number);
    return unique;
}

}
