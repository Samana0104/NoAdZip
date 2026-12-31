#include <QTemporaryDir>
#include <QTest>

#include "NArchiveRunner.h"
#include "NFileTree.h"

namespace NoAdZip
{

// Packs files, extracts them again, and compares.
class NPackTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void Folder_data();
    void Folder();
    void SingleFile_data();
    void SingleFile();
    void KeepsTimes();
    void RefusesFolderInStream();
    void RefusesPasswordInTar();
    void KeepsOldArchiveWhenCanceled();

private:
    QTemporaryDir source;
    NFileTree sample;
};

void NPackTest::initTestCase()
{
    this->sample = NFileTree::MakeSample();
    this->sample.Write(this->source.path());
    QVERIFY(NFileTree::Read(this->source.path()) == this->sample);
}

void NPackTest::Folder_data()
{
    QTest::addColumn<QString>("suffix");
    QTest::addColumn<int>("level");
    QTest::addColumn<QString>("password");

    const QStringList suffixes = NArchiveRunner().GetPackSuffixes();
    for(const QString& suffix : suffixes)
    {
        const bool canEncrypt = suffix.startsWith(QLatin1StringView("zip")) || suffix == QLatin1StringView("7z");
        const bool isStream = QStringList{ QStringLiteral("gz"), QStringLiteral("bz2"), QStringLiteral("xz"), QStringLiteral("zst"), QStringLiteral("lz4"), QStringLiteral("lz") }.contains(suffix);
        if(isStream)
        {
            continue; // holds a single file
        }
        for(const NPackLevel level : { NPackLevel::FAST, NPackLevel::NORMAL, NPackLevel::BEST })
        {
            const int number = static_cast<int>(level);
            QTest::addRow("%s level %d", qPrintable(suffix), number) << suffix << number << QString();
        }
        if(canEncrypt)
        {
            QTest::addRow("%s with password", qPrintable(suffix)) << suffix << static_cast<int>(NPackLevel::NORMAL) << QStringLiteral("비밀 pass");
        }
    }
}

void NPackTest::Folder()
{
    QFETCH(const QString, suffix);
    QFETCH(const int, level);
    QFETCH(const QString, password);

    const QTemporaryDir dir;
    const QString archivePath = dir.filePath(QStringLiteral("made.") + suffix);
    const QStringList paths{ this->source.filePath(QStringLiteral("readme.txt")), this->source.filePath(QStringLiteral("empty.txt")),
                             this->source.filePath(QStringLiteral("한글 폴더")), this->source.filePath(QStringLiteral("folder")) };
    NArchiveRunner runner;
    const NRunResult packed = runner.Pack(paths, archivePath, static_cast<NPackLevel>(level), password);
    QVERIFY2(packed.isOk, qPrintable(packed.error));

    const NRunResult extracted = runner.Extract(archivePath, dir.filePath(QStringLiteral("out")), password);
    QVERIFY2(extracted.isOk, qPrintable(extracted.error));
    QVERIFY(NFileTree::Read(dir.filePath(QStringLiteral("out"))) == this->sample);
}

void NPackTest::SingleFile_data()
{
    QTest::addColumn<QString>("suffix");
    const QStringList suffixes = NArchiveRunner().GetPackSuffixes();
    for(const QString& suffix : suffixes)
    {
        QTest::newRow(qPrintable(suffix)) << suffix;
    }
}

void NPackTest::SingleFile()
{
    QFETCH(const QString, suffix);
    const QMap<QString, QByteArray>& files = this->sample.GetFiles();
    for(auto iterator = files.cbegin(); iterator != files.cend(); ++iterator)
    {
        const QTemporaryDir dir;
        const QString name = QFileInfo(iterator.key()).fileName();
        const QString archivePath = dir.filePath(name + QLatin1Char('.') + suffix);
        NArchiveRunner runner;
        const NRunResult packed = runner.Pack({ this->source.filePath(iterator.key()) }, archivePath);
        QVERIFY2(packed.isOk, qPrintable(name + packed.error));
        const NRunResult extracted = runner.Extract(archivePath, dir.filePath(QStringLiteral("out")));
        QVERIFY2(extracted.isOk, qPrintable(name + extracted.error));

        NFileTree expected;
        expected.Add(name, iterator.value());
        QVERIFY2(NFileTree::Read(dir.filePath(QStringLiteral("out"))) == expected, qPrintable(name));
    }
}

void NPackTest::KeepsTimes()
{
    const QString path = QStringLiteral("readme.txt");
    const QDateTime expected = QFileInfo(this->source.filePath(path)).lastModified();
    for(const QString& suffix : { QStringLiteral("zip"), QStringLiteral("7z"), QStringLiteral("tar"), QStringLiteral("tar.zst"), QStringLiteral("gz"), QStringLiteral("zipx"), QStringLiteral("iso"), QStringLiteral("wim"), QStringLiteral("alz"), QStringLiteral("egg") })
    {
        const QTemporaryDir dir;
        const QString archivePath = dir.filePath(QStringLiteral("readme.txt.") + suffix);
        NArchiveRunner runner;
        QVERIFY(runner.Pack({ this->source.filePath(path) }, archivePath).isOk);
        QVERIFY(runner.Extract(archivePath, dir.filePath(QStringLiteral("out"))).isOk);
        const QDateTime modified = QFileInfo(dir.filePath(QStringLiteral("out/readme.txt"))).lastModified();
        QVERIFY2(modified == expected, qPrintable(suffix));
    }
}

void NPackTest::RefusesFolderInStream()
{
    const QTemporaryDir dir;
    const QString archivePath = dir.filePath(QStringLiteral("folder.gz"));
    const NRunResult packed = NArchiveRunner().Pack({ this->source.filePath(QStringLiteral("folder")) }, archivePath);
    QVERIFY(!packed.isOk && !packed.error.isEmpty());
    QVERIFY(!QFileInfo::exists(archivePath));
}

void NPackTest::RefusesPasswordInTar()
{
    // Never make an archive without a password when the user wanted one.
    const QTemporaryDir dir;
    const QString archivePath = dir.filePath(QStringLiteral("made.tar.gz"));
    const NRunResult packed = NArchiveRunner().Pack({ this->source.path() }, archivePath, NPackLevel::NORMAL, QStringLiteral("secret"));
    QVERIFY(!packed.isOk && !packed.error.isEmpty());
    QVERIFY(!QFileInfo::exists(archivePath));
}

void NPackTest::KeepsOldArchiveWhenCanceled()
{
    const QTemporaryDir dir;
    NFileTree old;
    old.Add(QStringLiteral("made.7z"), "old archive");
    old.Write(dir.path());
    NArchiveRunner runner;
    runner.CancelAt(0);
    const NRunResult packed = runner.Pack({ this->source.path() }, dir.filePath(QStringLiteral("made.7z")), NPackLevel::BEST);
    // The job may be over before the first report arrives.
    if(!packed.isOk)
    {
        QVERIFY(packed.isCanceled);
        QVERIFY(NFileTree::Read(dir.path()) == old);
    }
}

}

QTEST_GUILESS_MAIN(NoAdZip::NPackTest)
#include "NPackTest.moc"
