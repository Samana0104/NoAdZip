#include <QTest>

#include "NTimeDecoder.h"

namespace NoAdZip
{

class NTimeDecoderTest final : public QObject
{
    Q_OBJECT
private slots:
    void KeepsLocalTimes();
};

void NTimeDecoderTest::KeepsLocalTimes()
{
    // Include missing and repeated local times in New York and Berlin when running in those zones.
    constexpr std::array<std::array<quint32, 5>, 7> TIMES{ {
        { 1980, 1, 1, 0, 0 },
        { 2024, 2, 29, 12, 45 },
        { 2025, 3, 9, 2, 30 },
        { 2025, 3, 30, 2, 30 },
        { 2025, 10, 26, 2, 30 },
        { 2025, 11, 2, 1, 30 },
        { 2107, 12, 31, 23, 59 }
    } };
    NDosTimeCache times;
    for(const auto& [year, month, day, hour, minute] : TIMES)
    {
        const quint32 stamp = ((year - 1980) << 25) | (month << 21) | (day << 16) | (hour << 11) | (minute << 5) | 29;
        const QDateTime expected(QDate(year, month, day), QTime(hour, minute, 58));
        QCOMPARE(times.Decode(stamp), expected);
        QCOMPARE(times.Decode(stamp), expected);
        QVERIFY(!times.Decode(0).isValid());
        QVERIFY(!times.Decode(0).isValid());
    }
}

}

QTEST_GUILESS_MAIN(NoAdZip::NTimeDecoderTest)
#include "NTimeDecoderTest.moc"
