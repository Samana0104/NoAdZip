#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include "NArchiveRunner.h"
#include "NFileTree.h"

namespace NoAdZip
{

class NImageTest final : public QObject
{
    Q_OBJECT
private slots:
    void RefusesInvalidImages_data();
    void RefusesInvalidImages();
    void SeparatesHexRanges();
    void ExtractsSparseHoles();
    void KeepsFatBrowsing();
};

namespace
{

QByteArray Load(const QString& name)
{
    QFile fixture(QStringLiteral(TEST_DATA_DIR "/Extra/") + name);
    if(!fixture.open(QIODevice::ReadOnly))
    {
        qFatal("missing sample");
    }
    const QByteArray bytes = fixture.readAll();
    return bytes;
}

}

void NImageTest::RefusesInvalidImages_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QByteArray>("bytes");

    QByteArray asar = Load(QStringLiteral("app.asar"));
    const auto pos = asar.indexOf("hello.txt");
    QVERIFY(pos > 0);
    QTest::newRow("bad name") << QStringLiteral("file.asar") << QByteArray(asar).replace(pos, 9, "../id.txt");
    QTest::newRow("bad hash") << QStringLiteral("file.asar") << QByteArray(asar).replace("NoAdZip\n", "NoAdZap\n");
    QTest::newRow("bad record checksum") << QStringLiteral("file.hex") << QByteArray(":0100000001FE\n:0100010002FF\n:00000001FF\n");
    QTest::newRow("no end record") << QStringLiteral("file.hex") << QByteArray(":0100000001FE\n");
    QTest::newRow("overlap") << QStringLiteral("file.hex") << QByteArray(":0100000001FE\n:0100000001FE\n:00000001FF\n");
    QByteArray sparse = Load(QStringLiteral("system.sparse"));
    QTest::newRow("short chunk") << QStringLiteral("system.sparse") << sparse.chopped(1);
    qToLittleEndian<quint32>(0xFFFFFFFF, sparse.data() + 16);
    QTest::newRow("bad block count") << QStringLiteral("system.sparse") << sparse;
}

void NImageTest::RefusesInvalidImages()
{
    QFETCH(QString, name);
    QFETCH(QByteArray, bytes);
    QTemporaryDir dir;
    NFileTree tree;
    tree.Add(name, bytes);
    tree.Write(dir.path());
    NArchiveRunner runner;
    const NRunResult result = runner.Extract(dir.filePath(name), dir.filePath(QStringLiteral("out")));
    QVERIFY(!result.isOk);
    QVERIFY(!result.error.isEmpty());
}

void NImageTest::SeparatesHexRanges()
{
    QTemporaryDir dir;
    NFileTree tree;
    tree.Add(QStringLiteral("file.hex"), QByteArray(":020000040800F2\n:0100020003FA\n:0100000001FE\n:00000001FF"));
    tree.Write(dir.path());
    NArchiveRunner runner;
    const QString target = dir.filePath(QStringLiteral("out"));
    const NRunResult result = runner.Extract(dir.filePath(QStringLiteral("file.hex")), target);
    QVERIFY2(result.isOk, qPrintable(result.error));
    NFileTree expected;
    expected.Add(QStringLiteral("08000000.bin"), QByteArray(1, '\1'));
    expected.Add(QStringLiteral("08000002.bin"), QByteArray(1, '\3'));
    QVERIFY(NFileTree::Read(target) == expected);
}

void NImageTest::ExtractsSparseHoles()
{
    QTemporaryDir dir;
    NFileTree tree;
    // One skipped block, followed by a four-byte fill.
    const QByteArray bytes = QByteArray::fromHex("3aff26ed010000001c000c0008000000020000000200000000000000"
                                                 "c3ca0000010000000c000000c2ca0000010000001000000041424344");
    tree.Add(QStringLiteral("system.img"), bytes);
    tree.Write(dir.path());
    NArchiveRunner runner;
    const QString target = dir.filePath(QStringLiteral("out"));
    const NRunResult result = runner.Extract(dir.filePath(QStringLiteral("system.img")), target);
    QVERIFY2(result.isOk, qPrintable(result.error));
    NFileTree expected;
    expected.Add(QStringLiteral("system.raw"), QByteArray(8, '\0') + "ABCDABCD");
    QVERIFY(NFileTree::Read(target) == expected);
}

void NImageTest::KeepsFatBrowsing()
{
    QTemporaryDir dir;
    NArchiveRunner runner;
    const NRunResult unpacked = runner.Extract(QStringLiteral(TEST_DATA_DIR "/Extra/mixed.wic.gz"), dir.path());
    QVERIFY2(unpacked.isOk, qPrintable(unpacked.error));
    const QString path = dir.filePath(QStringLiteral("mixed.wic"));
    QFile disk(path);
    QVERIFY(disk.open(QIODevice::ReadWrite));
    // Remove the Linux partition from the MBR, leaving an empty FAT volume.
    QVERIFY(disk.seek(446 + 16));
    QCOMPARE(disk.write(QByteArray(16, '\0')), 16);
    disk.close();
    const NRunResult opened = runner.Open(path);
    QVERIFY2(opened.isOk, qPrintable(opened.error));
    QVERIFY(opened.entries.isEmpty());
}

}

QTEST_GUILESS_MAIN(NoAdZip::NImageTest)
#include "NImageTest.moc"
