#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include "NArchiveRunner.h"
#include "NFileTree.h"

namespace NoAdZip
{

// Extracts archives made by other programs and compares the files with what those programs extract.
class NFixtureTest final : public QObject
{
    Q_OBJECT
private slots:
    void Extracts_data();
    void Extracts();
    void AsksForPassword();
    void OpensLaterVolume();
};

void NFixtureTest::Extracts_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("password");
    QTest::addColumn<QString>("digest");

    const QStringList manifests{ QStringLiteral(TEST_DATA_DIR "/fixtures.csv"), QStringLiteral(TEST_DATA_DIR "/image-fixtures.csv") };
    for(const QString& path : manifests)
    {
        QFile table(path);
        QVERIFY2(table.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(path));
        const QStringList lines = QString::fromUtf8(table.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for(const QString& line : lines)
        {
            const QStringList cells = line.split(QLatin1Char(';'));
            QCOMPARE(cells.size(), 3);
            QTest::newRow(qPrintable(cells.at(0))) << cells.at(0) << cells.at(1) << cells.at(2);
        }
    }
}

void NFixtureTest::Extracts()
{
    QFETCH(const QString, name);
    QFETCH(const QString, password);
    QFETCH(const QString, digest);

    const QTemporaryDir dir;
    QString archivePath = QStringLiteral(TEST_DATA_DIR "/") + name;
    NArchiveRunner runner;
    if(name.endsWith(QLatin1StringView(".iso.gz")) || (name.startsWith(QLatin1StringView("Extra/")) && name.endsWith(QLatin1StringView(".gz"))))
    {
        // Too large to keep it unpacked
        const NRunResult unpacked = runner.Extract(archivePath, dir.filePath(QStringLiteral("image")));
        QVERIFY2(unpacked.isOk, qPrintable(unpacked.error));
        archivePath = dir.filePath(QStringLiteral("image/") + QFileInfo(name).completeBaseName());
    }

    const NRunResult opened = runner.Open(archivePath, password);
    QVERIFY2(opened.isOk, qPrintable(opened.error));
    QVERIFY(!opened.entries.isEmpty());

    const QString targetDir = dir.filePath(QStringLiteral("out"));
    const NRunResult extracted = runner.Extract(archivePath, targetDir, password);
    QVERIFY2(extracted.isOk, qPrintable(extracted.error));
    const NFileTree tree = NFileTree::Read(targetDir);
    QVERIFY2(tree.GetDigest() == digest, qPrintable(QStringList(tree.GetFiles().keys()).join(QStringLiteral(", "))));
}

void NFixtureTest::AsksForPassword()
{
    const QStringList names{
        QStringLiteral("Tree/tree-secret-aes.zip"), QStringLiteral("Tree/tree-secret-zipcrypto.zip"), QStringLiteral("Tree/tree-secret-names.7z"),
        QStringLiteral("LibArchive/rar4_solid_encrypted.rar"), QStringLiteral("LibArchive/rar5_solid_encrypted_filenames.rar"),
        QStringLiteral("EggDotNet/lorem_long_aes256.egg"), QStringLiteral("Unalz/enc_deflate.alz")
    };
    for(const QString& name : names)
    {
        const QTemporaryDir dir;
        const QString archivePath = QStringLiteral(TEST_DATA_DIR "/") + name;
        NArchiveRunner runner;
        const NRunResult asked = runner.Extract(archivePath, dir.path());
        QVERIFY2(asked.isPasswordNeeded && !asked.isPasswordWrong, qPrintable(name));
        const NRunResult refused = runner.Extract(archivePath, dir.path(), QStringLiteral("not it"));
        QVERIFY2(!refused.isOk, qPrintable(name));
        QVERIFY2(refused.isPasswordWrong, qPrintable(name + refused.error));
        QVERIFY2(NFileTree::Read(dir.path()).GetFiles().isEmpty(), qPrintable(name));
    }
}

void NFixtureTest::OpensLaterVolume()
{
    const QTemporaryDir dir;
    NArchiveRunner runner;
    const NRunResult first = runner.Open(QStringLiteral(TEST_DATA_DIR "/Tree/volumes.7z.001"));
    const NRunResult later = runner.Open(QStringLiteral(TEST_DATA_DIR "/Tree/volumes.7z.003"));
    QVERIFY(first.isOk);
    QVERIFY2(later.isOk, qPrintable(later.error));
    QCOMPARE(later.entries.size(), first.entries.size());
}

}

QTEST_GUILESS_MAIN(NoAdZip::NFixtureTest)
#include "NFixtureTest.moc"
