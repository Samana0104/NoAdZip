#pragma once

#include "NArchiveError.h"
#include "NPackItem.h"

namespace NoAdZip
{

// Values for the fields of new archives, which are often too small for any file
class NPackField final
{
public:
    NPackField() = delete;

    // Throws TOO_LARGE if the number does not fit.
    template <typename TNumber>
        requires std::is_unsigned_v<TNumber>
    [[nodiscard]] static TNumber Fit(quint64 value)
    {
        if(value > std::numeric_limits<TNumber>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        return static_cast<TNumber>(value);
    }

    // The path of a file in UTF-8. Throws UNSUPPORTED if it is longer than the format allows.
    [[nodiscard]] static QByteArray GetPath(const NPackItem& item, char separator, qsizetype maxSize = std::numeric_limits<quint16>::max())
    {
        const QByteArray path = item.path.toUtf8().replace('/', separator);
        if(path.size() > maxSize)
        {
            ThrowUnsupported(item.path);
        }
        return path;
    }

    // A name for formats from the time of MS-DOS. Old programs use the code page of the system, so Korean names get the Korean one.
    [[nodiscard]] static QByteArray GetDosName(const QString& name);

    // Fills the rest of a field with zeros.
    [[nodiscard]] static QByteArray Pad(QByteArray text, qsizetype size)
    {
        text.resize(size, '\0');
        return text;
    }
};

}
