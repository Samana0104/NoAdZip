#pragma once

#include <QByteArray>
#include <QString>

namespace NoAdZip
{

// The tables about letters that come with the PDF standard
class NPdfLetters final
{
public:
    enum class NTable : quint8
    {
        STANDARD = 1,
        WINDOWS,
        MAC,
        SYMBOLS,
        DINGBATS,
        WIDTHS, // of Helvetica, for the codes of Windows
        KOREAN,
        CHINESE,
        TRADITIONAL_CHINESE,
        JAPANESE
    };

    NPdfLetters() = delete;

    // 0 for no letter
    [[nodiscard]] static std::span<const quint16> GetTable(NTable table);
    // The letter with a name such as "Aacute" or "uni00C1". Returns an empty text for unknown names.
    [[nodiscard]] static QString Find(const QByteArray& name);
};

}
