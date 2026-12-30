#pragma once

#include <QDateTime>

namespace NoAdZip
{

// Turns QDateTime into the time formats of archives. Invalid times become 0.
class NTimeEncoder final
{
public:
    NTimeEncoder() = delete;

    // Local time as in MS-DOS: date in the high 16 bits, time in the low 16 bits. Before 1980 is not possible.
    [[nodiscard]] static quint32 ToDos(const QDateTime& time);
    // 100 ns steps since 1601, as in Windows
    [[nodiscard]] static quint64 ToFileTime(const QDateTime& time);
    // Seconds since 1970
    [[nodiscard]] static qint64 ToUnix(const QDateTime& time);
};

}
