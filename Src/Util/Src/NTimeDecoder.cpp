#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FILE_TIMES_PER_MS = 10000;
constexpr qint64 FILE_TIME_EPOCH_MS = 11644473600000; // from 1601 to 1970
constexpr qint64 MAX_UNIX_SECONDS = 253402300799;     // end of the year 9999

QDateTime DecodeDos(quint32 value, const QTimeZone* zone)
{
    constexpr int FIRST_YEAR = 1980;
    const QDate date(FIRST_YEAR + static_cast<int>(value >> 25), static_cast<int>((value >> 21) & 0x0F), static_cast<int>((value >> 16) & 0x1F));
    const QTime time(static_cast<int>((value >> 11) & 0x1F), static_cast<int>((value >> 5) & 0x3F), static_cast<int>((value & 0x1F) * 2));
    QDateTime result;
    if(date.isValid() && time.isValid())
    {
        // Resolving local wall time through the system for each file can dominate ZIP listing.
        // Use the original local conversion for ambiguous or missing times at a clock change.
        if(zone && zone->isValid())
        {
            const QDateTime zoned(date, time, *zone, QDateTime::TransitionResolution::Reject);
            if(zoned.isValid())
            {
                result = zoned.toLocalTime();
            }
        }
        if(!result.isValid() || result.date() != date || result.time() != time)
        {
            result = QDateTime(date, time);
        }
    }
    return result;
}

}

QDateTime NDosTimeCache::Decode(quint32 value)
{
    if(this->lastValue != value)
    {
#if QT_CONFIG(timezone)
        this->lastTime = DecodeDos(value, &this->zone);
#else
        this->lastTime = NTimeDecoder::FromDos(value);
#endif
        this->lastValue = value;
    }
    return this->lastTime;
}

QDateTime NTimeDecoder::FromDos(quint32 value)
{
    const QDateTime result = DecodeDos(value, nullptr);
    return result;
}

QDateTime NTimeDecoder::FromFileTime(quint64 value)
{
    QDateTime result;
    if(value != 0)
    {
        result = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(value / FILE_TIMES_PER_MS) - FILE_TIME_EPOCH_MS);
    }
    return result;
}

QDateTime NTimeDecoder::FromUnix(qint64 seconds)
{
    QDateTime result;
    if(seconds != 0 && std::abs(seconds) <= MAX_UNIX_SECONDS)
    {
        result = QDateTime::fromSecsSinceEpoch(seconds);
    }
    return result;
}

}
