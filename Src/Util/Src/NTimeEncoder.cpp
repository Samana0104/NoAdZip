#include "NTimeEncoder.h"

namespace NoAdZip
{

quint32 NTimeEncoder::ToDos(const QDateTime& time)
{
    constexpr int FIRST_YEAR = 1980;
    constexpr int LAST_YEAR = FIRST_YEAR + 127;
    constexpr quint32 FIRST_DAY = (1U << 21) | (1U << 16); // January 1st, 1980
    const QDateTime local = time.toLocalTime();
    const QDate date = local.date();
    quint32 value = FIRST_DAY;
    if(time.isValid() && date.year() >= FIRST_YEAR && date.year() <= LAST_YEAR)
    {
        const QTime clock = local.time();
        value = static_cast<quint32>(date.year() - FIRST_YEAR) << 25 | static_cast<quint32>(date.month()) << 21 | static_cast<quint32>(date.day()) << 16 | static_cast<quint32>(clock.hour()) << 11 | static_cast<quint32>(clock.minute()) << 5 | static_cast<quint32>(clock.second()) / 2;
    }
    return value;
}

quint64 NTimeEncoder::ToFileTime(const QDateTime& time)
{
    constexpr qint64 FILE_TIMES_PER_MS = 10000;
    constexpr qint64 FILE_TIME_EPOCH_MS = 11644473600000; // from 1601 to 1970
    const qint64 milliseconds = time.isValid() ? time.toMSecsSinceEpoch() + FILE_TIME_EPOCH_MS : 0;
    return static_cast<quint64>(std::max<qint64>(milliseconds, 0) * FILE_TIMES_PER_MS);
}

qint64 NTimeEncoder::ToUnix(const QDateTime& time)
{
    return time.isValid() ? time.toSecsSinceEpoch() : 0;
}

}
