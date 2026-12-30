#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include "NArchiveRunner.h"
#include "NFileTree.h"
#include "NSafePath.h"

namespace NoAdZip
{

// Archives that try to write outside the target folder, or over files that exist.
class NSafetyTest final : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();
    void SkipsUnsafePaths();
    void SkipsUnsafeLinks();
    void DoesNotWriteThroughLinks();
    void DoesNotFollowOldLinks();
    void KeepsExistingFiles();
    void KeepsEntriesWithSameName();
    void CleansNames();
    void Cancels();

private:
    static constexpr char FILE_TYPE = '0';
    static constexpr char LINK_TYPE = '2';
    static constexpr char FOLDER_TYPE = '5';

    // Adds an entry to the tar file.
    void Add(char type, const QByteArray& name, const QByteArray& content);
    [[nodiscard]] NRunResult Extract();
    [[nodiscard]] bool IsLink(const QString& path) const;

    std::optional<QTemporaryDir> dir;
    QByteArray tar;
    QString targetDir;
};

void NSafetyTest::init()
{
    this->dir.emplace();
    this->tar.clear();
    this->targetDir = this->dir->filePath(QStringLiteral("a/b/target"));
}

void NSafetyTest::cleanup()
{
    this->dir.reset();
}

void NSafetyTest::Add(char type, const QByteArray& name, const QByteArray& content)
{
    constexpr qsizetype BLOCK_SIZE = 512;
    constexpr qsizetype NAME_SIZE = 100;
    constexpr qsizetype CHECKSUM_OFFSET = 148;
    const bool isFile = type == FILE_TYPE;
    QByteArray header = name.leftJustified(NAME_SIZE, '\0');
    header += QByteArray("0000644\0"
                         "0000000\0"
                         "0000000\0",
                         24);
    header += QByteArray::number(isFile ? content.size() : 0, 8).rightJustified(11, '0') + '\0';
    header += QByteArray("14524770400\0", 12) + QByteArray(8, ' ') + type;
    header += (isFile ? QByteArray() : content).leftJustified(NAME_SIZE, '\0');
    header += QByteArray("ustar\0"
                         "00",
                         8);
    header = header.leftJustified(BLOCK_SIZE, '\0');
    int sum = 0;
    for(const char value : header)
    {
        sum += static_cast<quint8>(value);
    }
    header.replace(CHECKSUM_OFFSET, 7, QByteArray::number(sum, 8).rightJustified(6, '0') + '\0');
    this->tar += header;
    if(isFile)
    {
        this->tar += content.leftJustified((content.size() + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE, '\0');
    }
}

NRunResult NSafetyTest::Extract()
{
    NFileTree archive;
    archive.Add(QStringLiteral("evil.tar"), this->tar + QByteArray(1024, '\0'));
    archive.Write(this->dir->path());
    const NRunResult result = NArchiveRunner().Extract(this->dir->filePath(QStringLiteral("evil.tar")), this->targetDir);
    return result;
}

bool NSafetyTest::IsLink(const QString& path) const
{
    const bool isLink = QFileInfo(this->targetDir + QLatin1Char('/') + path).isSymLink();
    return isLink;
}

void NSafetyTest::SkipsUnsafePaths()
{
    Add(FILE_TYPE, "good.txt", "good");
    Add(FILE_TYPE, "../evil.txt", "evil");
    Add(FILE_TYPE, "folder/../../evil.txt", "evil");
    Add(FILE_TYPE, "/evil.txt", "evil");
    Add(FOLDER_TYPE, "../evil", {});
#ifdef Q_OS_WIN
    Add(FILE_TYPE, "..\\evil.txt", "evil");
    Add(FILE_TYPE, "C:evil.txt", "evil");
    Add(FILE_TYPE, "C:\\evil.txt", "evil");
    Add(FILE_TYPE, "\\\\?\\C:\\evil.txt", "evil");
#endif
    Add(FILE_TYPE, "last.txt", "last");
    const NRunResult result = Extract();
    QVERIFY(!result.isOk && !result.error.isEmpty());

    NFileTree expected;
    expected.Add(QStringLiteral("a/b/target/good.txt"), "good");
    expected.Add(QStringLiteral("a/b/target/last.txt"), "last");
    expected.Add(QStringLiteral("evil.tar"), this->tar + QByteArray(1024, '\0'));
    QCOMPARE(NFileTree::Read(this->dir->path()).GetFiles().keys(), expected.GetFiles().keys());
    QVERIFY(!QFileInfo::exists(this->dir->filePath(QStringLiteral("a/b/evil"))));
}

void NSafetyTest::SkipsUnsafeLinks()
{
    Add(FILE_TYPE, "s/file.txt", "file");
    Add(FILE_TYPE, "p/q/file.txt", "file");
    Add(LINK_TYPE, "up", "..");
    Add(LINK_TYPE, "absolute", "/etc");
    Add(LINK_TYPE, "p/later", "q/../../..");
    // Looks as if it were three folders deep, but is in a folder at the top.
    Add(LINK_TYPE, "p/q/link", "../../s");
    Add(LINK_TYPE, "p/q/link/up", "../../..");
#ifdef Q_OS_WIN
    Add(LINK_TYPE, "drive", "C:\\Windows");
#endif
    const NRunResult result = Extract();
    QVERIFY(!result.isOk);
    for(const char* name : { "up", "absolute", "p/later", "s/up", "drive" })
    {
        QVERIFY2(!IsLink(QString::fromLatin1(name)), name);
    }
}

void NSafetyTest::DoesNotWriteThroughLinks()
{
    Add(LINK_TYPE, "link", "..");
    Add(FILE_TYPE, "link/evil.txt", "evil");
    Add(LINK_TYPE, "file.txt", "../evil2.txt");
    Add(FILE_TYPE, "file.txt", "evil");
    (void)Extract();
    QVERIFY(!QFileInfo::exists(this->dir->filePath(QStringLiteral("a/b/evil.txt"))));
    QVERIFY(!QFileInfo::exists(this->dir->filePath(QStringLiteral("a/b/evil2.txt"))));
}

void NSafetyTest::DoesNotFollowOldLinks()
{
    // The folder has a link that leads out of it before anything is extracted.
    const QString outside = this->dir->filePath(QStringLiteral("outside"));
    QVERIFY(QDir().mkpath(outside));
    QVERIFY(QDir().mkpath(this->targetDir));
#ifdef Q_OS_WIN
    // Junctions need no rights.
    QProcess process;
    process.setProgram(QStringLiteral("cmd"));
    process.setArguments({ QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                           QDir::toNativeSeparators(this->targetDir + QStringLiteral("/link")), QDir::toNativeSeparators(outside) });
    process.start();
    QVERIFY(process.waitForFinished());
    QCOMPARE(process.exitCode(), 0);
#else
    QVERIFY(QFile::link(outside, this->targetDir + QStringLiteral("/link")));
#endif
    Add(FILE_TYPE, "link/evil.txt", "evil");
    Add(FILE_TYPE, "good.txt", "good");
    const NRunResult result = Extract();
    QVERIFY(!result.isOk);
    QVERIFY(QDir(outside).isEmpty());
    QVERIFY(QFileInfo::exists(this->targetDir + QStringLiteral("/good.txt")));
}

void NSafetyTest::KeepsExistingFiles()
{
    NFileTree old;
    old.Add(QStringLiteral("notes.txt"), "mine");
    old.Add(QStringLiteral("notes (2).txt"), "also mine");
    old.Write(this->targetDir);
    Add(FILE_TYPE, "notes.txt", "new");
    QVERIFY(Extract().isOk);

    NFileTree expected;
    expected.Add(QStringLiteral("notes.txt"), "mine");
    expected.Add(QStringLiteral("notes (2).txt"), "also mine");
    expected.Add(QStringLiteral("notes (3).txt"), "new");
    QVERIFY(NFileTree::Read(this->targetDir) == expected);
}

void NSafetyTest::KeepsEntriesWithSameName()
{
    Add(FILE_TYPE, "same.txt", "old");
    Add(FILE_TYPE, "same.txt", "new"); // tar appends the new version of a file
    Add(FILE_TYPE, "SAME.txt", "other");
    QVERIFY(Extract().isOk);

    NFileTree expected;
    expected.Add(QStringLiteral("same.txt"), "new");
    expected.Add(QStringLiteral("SAME (2).txt"), "other");
    QVERIFY(NFileTree::Read(this->targetDir) == expected);
}

void NSafetyTest::CleansNames()
{
    QCOMPARE(NSafePath::Clean(QStringLiteral("./a//b/./c")), QStringLiteral("a/b/c"));
    QCOMPARE(NSafePath::Clean(QStringLiteral("a/../b")), std::nullopt);
    QCOMPARE(NSafePath::Clean(QStringLiteral("line\nbreak")), QStringLiteral("line_break"));
#ifdef Q_OS_WIN
    QCOMPARE(NSafePath::Clean(QStringLiteral("a/con.txt")), QStringLiteral("a/_con.txt"));
    QCOMPARE(NSafePath::Clean(QStringLiteral("a. /b?:c")), QStringLiteral("a._/b__c"));
    QCOMPARE(NSafePath::Clean(QStringLiteral("c:/a")), std::nullopt);
#endif
}

void NSafetyTest::Cancels()
{
    const QByteArray content(4 * 1024 * 1024, 'x');
    for(int index = 0; index < 16; index++)
    {
        Add(FILE_TYPE, "file" + QByteArray::number(index), content);
    }
    NFileTree archive;
    archive.Add(QStringLiteral("large.tar"), this->tar);
    archive.Write(this->dir->path());
    NArchiveRunner runner;
    runner.CancelAt(0);
    const NRunResult result = runner.Extract(this->dir->filePath(QStringLiteral("large.tar")), this->targetDir);
    // The job may be over before the first report arrives. Files must be complete in any case.
    QVERIFY(result.isCanceled || result.isOk);
    const QMap<QString, QByteArray> files = NFileTree::Read(this->targetDir).GetFiles();
    for(const QByteArray& file : files)
    {
        QVERIFY(file == content);
    }
}

}

QTEST_GUILESS_MAIN(NoAdZip::NSafetyTest)
#include "NSafetyTest.moc"
