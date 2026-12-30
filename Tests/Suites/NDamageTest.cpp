#include <QDirIterator>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

#include "NArchiveRunner.h"
#include "NFileTree.h"

namespace NoAdZip
{

// Damaged archives must end in an error or in files, never in a crash, a hang, or files somewhere else.
class NDamageTest final : public QObject
{
    Q_OBJECT
private slots:
    void Survives_data();
    void Survives();

private:
    static void Try(const QString& name, const QByteArray& data);
};

void NDamageTest::Survives_data()
{
    QTest::addColumn<QString>("path");
    const QDir root(QStringLiteral(TEST_DATA_DIR));
    QDirIterator iterator(root.path(), QDir::Files, QDirIterator::Subdirectories);
    while(iterator.hasNext())
    {
        const QString path = iterator.next();
        const QString name = root.relativeFilePath(path);
        if(!name.endsWith(QLatin1StringView(".txt")) && name.contains(QLatin1Char('/')))
        {
            QTest::newRow(qPrintable(name)) << path;
        }
    }
}

void NDamageTest::Survives()
{
    constexpr int CUT_COUNT = 5;
    constexpr int FLIP_COUNT = 12;
    constexpr qsizetype HEADER_SIZE = 96; // most fields that matter are near the start or the end

    QFETCH(const QString, path);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray original = file.readAll();
    const QString name = QFileInfo(path).fileName();
    for(int cut = 0; cut < CUT_COUNT; cut++)
    {
        Try(name, original.first(original.size() * cut / CUT_COUNT));
    }
    Try(name, original.chopped(1));

    QRandomGenerator random(static_cast<quint32>(qHash(name, 1)));
    for(int flip = 0; flip < FLIP_COUNT; flip++)
    {
        QByteArray damaged = original;
        const int count = 1 + random.bounded(3);
        for(int index = 0; index < count; index++)
        {
            const qsizetype range = flip % 3 == 0 ? damaged.size() : qMin(HEADER_SIZE, damaged.size());
            const qsizetype offset = random.bounded(range);
            const qsizetype position = flip % 3 == 2 ? damaged.size() - 1 - offset : offset;
            damaged[position] = static_cast<char>(random.bounded(256));
        }
        Try(name, damaged);
    }
}

void NDamageTest::Try(const QString& name, const QByteArray& data)
{
    const QTemporaryDir dir;
    NFileTree archive;
    archive.Add(name, data);
    archive.Write(dir.path());
    NArchiveRunner runner;
    const NRunResult result = runner.Extract(dir.filePath(name), dir.filePath(QStringLiteral("out/target")));
    QVERIFY(result.isOk || result.isPasswordNeeded || !result.error.isEmpty());

    const QStringList inside = QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    QVERIFY(inside == QStringList({ name }) || inside.size() == 2);
    const QStringList beside = QDir(dir.filePath(QStringLiteral("out"))).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    QVERIFY(beside.size() <= 1);
}

}

QTEST_GUILESS_MAIN(NoAdZip::NDamageTest)
#include "NDamageTest.moc"
