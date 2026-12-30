#pragma once

#include <QDateTime>
#include <QTimeZone>

namespace NoAdZip
{

// One per archive. A batch of files often shares the same DOS timestamp.
class NDosTimeCache final
{
public:
    [[nodiscard]] QDateTime Decode(quint32 value);

private:
    std::optional<quint32> lastValue;
    QDateTime lastTime;
#if QT_CONFIG(timezone)
    const QTimeZone zone = QTimeZone::systemTimeZone();
#endif
};

// Turns the time formats of archives into QDateTime.
class NTimeDecoder final
{
public:
    NTimeDecoder() = delete;

    // Local time as in MS-DOS: date in the high 16 bits, time in the low 16 bits
    [[nodiscard]] static QDateTime FromDos(quint32 value);
    // 100 ns steps since 1601, as in Windows
    [[nodiscard]] static QDateTime FromFileTime(quint64 value);
    // Seconds since 1970. 0 means that there is no time.
    [[nodiscard]] static QDateTime FromUnix(qint64 seconds);
};

}
