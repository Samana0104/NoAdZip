#pragma once

#include <QHash>
#include <QSet>

namespace NoAdZip
{

// Names as MS-DOS had them, with up to 8 letters and 3 more. Use one for each folder.
class NShortNames final
{
public:
    struct NName
    {
        QByteArray letters;  // filled with spaces, without the dot
        bool isSame = false; // Old programs show the whole name.

        [[nodiscard]] QByteArray GetText() const;
    };

    // Gives different names even if the beginnings are equal.
    [[nodiscard]] NName Add(const QString& name);
    // For formats that also keep small letters: the name as it is if it is short enough
    [[nodiscard]] QByteArray AddText(const QString& name);

private:
    static constexpr qsizetype BASE_SIZE = 8;
    static constexpr qsizetype NAME_SIZE = 11;

    [[nodiscard]] static QByteArray Clean(const QString& text, qsizetype size);

    QHash<QByteArray, int> numbers; // the last one for each beginning
    QSet<QByteArray> used;
};

}
