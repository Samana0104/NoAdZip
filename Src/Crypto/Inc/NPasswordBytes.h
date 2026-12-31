#pragma once

#include <QByteArray>
#include <QString>

#include "NByteSource.h"

namespace NoAdZip
{

// Many formats do not say how the letters of a password become bytes. This matters only for letters outside of ASCII.
class NPasswordBytes final
{
public:
    NPasswordBytes() = delete;

    // Returns the unpacked data of a file
    using NOpen = std::function<NSourcePtr(const QByteArray& password)>;

    // Calls open with the password in UTF-8 or in the Korean code page. size: of the unpacked data. crc: nullopt if the data checks itself
    [[nodiscard]] static NSourcePtr Try(const QString& password, quint64 size, std::optional<quint32> crc, const NOpen& open);

private:
    // Only says if the password can be right, unless isComplete is set. That reads all of the data.
    [[nodiscard]] static bool IsRight(const QByteArray& password, quint64 size, std::optional<quint32> crc, const NOpen& open, bool isComplete);
};

}
