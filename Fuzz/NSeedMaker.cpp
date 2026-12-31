#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "N7zWriter.h"
#include "NAlzWriter.h"
#include "NDeflateEncoder.h"
#include "NEggWriter.h"
#include "NFuzzArchive.h"
#include "NLzmaPacker.h"
#include "NVectorSink.h"
#include "NZipWriter.h"
#include "NZstdEncoder.h"

using namespace NoAdZip;

namespace
{

constexpr quint32 RANDOM_SEED = 7; // the same files every time
constexpr std::array LEVELS{ NPackLevel::FAST, NPackLevel::BEST };

void Write(const QString& dir, const QString& name, std::span<const quint8> data)
{
    QDir().mkpath(dir);
    QFile file(dir + QLatin1Char('/') + name);
    if(!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<const char*>(data.data()), static_cast<qint64>(data.size())) != static_cast<qint64>(data.size()))
    {
        qFatal("cannot write %s", qPrintable(file.fileName()));
    }
}

std::vector<quint8> Join(quint8 first, std::span<const quint8> data)
{
    std::vector<quint8> joined{ first };
    joined.insert(joined.end(), data.begin(), data.end());
    return joined;
}

std::vector<quint8> MakeNoise(QRandomGenerator& random, size_t size)
{
    std::vector<quint8> noise(size);
    for(quint8& byte : noise)
    {
        byte = static_cast<quint8>(random.bounded(256));
    }
    return noise;
}

// Words, long repeats and noise, so that the encoders use most of what the methods offer
std::vector<std::vector<quint8>> MakeSamples(QRandomGenerator& random)
{
    constexpr int WORD_COUNT = 400;
    constexpr size_t REPEAT_SIZE = 3000;
    constexpr size_t NOISE_SIZE = 300;
    static const QList<QByteArray> WORDS{ "archive ", "file ", "zipper ", "folder ", "the ", "a ", "packs ", "opens ", "without ads\n" };
    std::vector<quint8> text;
    for(int index = 0; index < WORD_COUNT; index++)
    {
        const QByteArray& word = WORDS.at(random.bounded(WORDS.size()));
        text.insert(text.end(), word.begin(), word.end());
    }
    const std::vector<quint8> noise = MakeNoise(random, NOISE_SIZE);
    std::vector<quint8> mixed(REPEAT_SIZE, 'x');
    mixed.insert(mixed.end(), noise.begin(), noise.end());
    mixed.insert(mixed.end(), text.begin(), text.end());
    mixed.insert(mixed.end(), noise.begin(), noise.end());
    return { {}, { 'a' }, text, noise, mixed };
}

void WriteBytes(const QString& dir, const QString& name, const QByteArray& data)
{
    Write(dir, name, { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) });
}

QByteArray ReadBytes(const QString& path)
{
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))
    {
        qFatal("cannot read %s", qPrintable(path));
    }
    const QByteArray data = file.readAll();
    return data;
}

// Archives with a folder and two files, made by the writers of the app
void MakeArchives(const QString& root, const std::vector<quint8>& text, const std::vector<quint8>& mixed)
{
    const QTemporaryDir temp;
    Write(temp.path(), QStringLiteral("text"), text);
    Write(temp.path(), QStringLiteral("mixed"), mixed);
    const QDateTime modified = QDateTime::fromSecsSinceEpoch(1700000000);
    NPackItem folder;
    folder.path = QStringLiteral("folder");
    folder.modified = modified;
    folder.isDirectory = true;
    const auto makeFile = [&](const QString& source, const QString& path, size_t size)
    {
        NPackItem item;
        item.source = temp.filePath(source);
        item.path = path;
        item.size = size;
        item.modified = modified;
        return item;
    };
    NPackJob job;
    job.items = { folder, makeFile(QStringLiteral("text"), QStringLiteral("folder/a.txt"), text.size()), makeFile(QStringLiteral("mixed"), QStringLiteral("b.exe"), mixed.size()) };

    const NPackMonitor monitor([](quint64)
                               {
                                   return true;
                               });
    const NPackInput input(monitor);
    const auto write = [&](const NArchiveWriter& writer, const QString& fuzzer)
    {
        const QStringList suffixes = writer.GetSuffixes();
        for(const QString& suffix : suffixes)
        {
            for(const NPackLevel level : LEVELS)
            {
                job.suffix = suffix;
                job.level = level;
                const QString name = QStringLiteral("made-%1-%2").arg(suffix).arg(static_cast<int>(level));
                const QString dir = root + QLatin1Char('/') + fuzzer;
                QDir().mkpath(dir);
                NFileWriter out(dir + QLatin1Char('/') + name);
                writer.Write(job, input, out);
                out.Commit();
            }
        }
    };
    write(NZipWriter(), QStringLiteral("NZipFormatFuzz"));
    write(N7zWriter(), QStringLiteral("N7zFormatFuzz"));
    write(NAlzWriter(), QStringLiteral("NAlzFormatFuzz"));
    write(NEggWriter(), QStringLiteral("NEggFormatFuzz"));
}

// Nothing here can make RAR files. These have headers written by hand and one stored and one packed file with noise.
// The checksums of the headers are 0, because the fuzzers ignore them.
void MakeRarArchives(const QString& root, const std::vector<quint8>& noise)
{
    const QString dir = root + QStringLiteral("/NRarFormatFuzz");
    const QByteArray data(reinterpret_cast<const char*>(noise.data()), 100);

    const QByteArray start4 = QByteArray::fromHex("526172211a0700") + QByteArray::fromHex("0000730000 0d00 000000000000");
    const auto makeFile4 = [&](char method)
    {
        // Type, flags, size, packed size, size, system, checksum, time, version, method, size of the name, attributes
        const QByteArray header = QByteArray::fromHex("0000740080 2500 64000000 64000000 03 00000000 0000 2157 1d") + method + QByteArray::fromHex("0500 a4810000") + "a.txt";
        const QByteArray file = header + data;
        return file;
    };
    const QByteArray end4 = QByteArray::fromHex("00007b0040 0700");
    WriteBytes(dir, QStringLiteral("rar4"), start4 + makeFile4(0x30) + makeFile4(0x33) + end4);

    const QByteArray start5 = QByteArray::fromHex("526172211a070100") + QByteArray::fromHex("00000000 03 01 00 00");
    const auto makeFile5 = [&](const QByteArray& packing)
    {
        // Size, type, flags, size of the data, flags of the file, size, attributes, packing, system, size of the name
        const QByteArray body = QByteArray::fromHex("02 02 64 00 64 a48302") + packing + QByteArray::fromHex("01 05") + "a.txt";
        const QByteArray file = QByteArray(4, '\0') + static_cast<char>(body.size()) + body + data;
        return file;
    };
    const QByteArray end5 = QByteArray::fromHex("00000000 03 05 00 00");
    WriteBytes(dir, QStringLiteral("rar5"), start5 + makeFile5(QByteArray::fromHex("8000")) + makeFile5(QByteArray::fromHex("8003")) + end5);
}

// Needs the package ntfs-3g. Without it, the fuzzer for NTFS has to start from nothing.
void MakeNtfsImage(const QString& root, const std::vector<quint8>& text)
{
    const QString dir = root + QStringLiteral("/NNtfsFormatFuzz");
    WriteBytes(dir, QStringLiteral("empty"), {});
    const QStringList places{ QStringLiteral("/usr/sbin"), QStringLiteral("/sbin"), QStringLiteral("/usr/bin") };
    QString mkntfs = QStandardPaths::findExecutable(QStringLiteral("mkntfs"));
    mkntfs = mkntfs.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("mkntfs"), places) : mkntfs;
    const QString ntfscp = QStandardPaths::findExecutable(QStringLiteral("ntfscp"));
    if(mkntfs.isEmpty() || ntfscp.isEmpty())
    {
        qWarning("mkntfs and ntfscp not found: no NTFS image to start with");
        return;
    }

    const QTemporaryDir temp;
    Write(temp.path(), QStringLiteral("text"), text);
    Write(temp.path(), QStringLiteral("small"), std::span(text).first(100)); // fits into the record of the file
    const QString image = temp.filePath(QStringLiteral("image"));
    WriteBytes(temp.path(), QStringLiteral("image"), QByteArray(NFuzzArchive::IMAGE_SIZE, '\0'));
    const QStringList options{ QStringLiteral("-F"), QStringLiteral("-q"), QStringLiteral("-Q"), QStringLiteral("-s"), QStringLiteral("512"), QStringLiteral("-c"), QStringLiteral("512"),
                               QStringLiteral("-p"), QStringLiteral("0"), QStringLiteral("-H"), QStringLiteral("0"), QStringLiteral("-S"), QStringLiteral("0"), image };
    const bool isMade = QProcess::execute(mkntfs, options) == 0
                        && QProcess::execute(ntfscp, { QStringLiteral("-f"), image, temp.filePath(QStringLiteral("text")), QStringLiteral("text.txt") }) == 0
                        && QProcess::execute(ntfscp, { QStringLiteral("-f"), image, temp.filePath(QStringLiteral("small")), QStringLiteral("small.txt") }) == 0;
    if(!isMade)
    {
        qFatal("cannot make the NTFS image");
    }
    WriteBytes(dir, QStringLiteral("made"), NFuzzArchive::PackImage(ReadBytes(image)));
}

}

// Usage: NSeedMaker <folder>. Makes a folder with inputs for each fuzzer.
int main(int argc, char* argv[])
{
    const QCoreApplication app(argc, argv);
    if(argc != 2)
    {
        qFatal("usage: NSeedMaker <folder>");
    }
    const QString root = QString::fromLocal8Bit(argv[1]);
    QRandomGenerator random(RANDOM_SEED);

    const std::vector<std::vector<quint8>> samples = MakeSamples(random);
    for(size_t index = 0; index < samples.size(); index++)
    {
        const std::vector<quint8>& sample = samples[index];
        for(const NPackLevel level : LEVELS)
        {
            const QString name = QStringLiteral("sample%1-%2").arg(index).arg(static_cast<int>(level));
            const std::vector<quint8> deflated = NDeflateEncoder::Pack(sample, 0, true, level);
            Write(root + QStringLiteral("/NInflateFuzz"), name, Join(0, deflated));

            NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(level);
            settings.dictionarySize = 64 * 1024;
            const std::vector<quint8> lzma = NLzmaPacker(sample, settings).PackLzma();
            Write(root + QStringLiteral("/NLzmaFuzz"), name, Join(settings.props.ToByte(), lzma));
            constexpr quint8 DICTIONARY_PROPERTY = 8; // 64 KiB
            std::vector<quint8> lzma2 = NLzmaPacker(sample, settings).PackLzma2();
            lzma2.push_back(0); // the end mark
            Write(root + QStringLiteral("/NLzma2Fuzz"), name, Join(DICTIONARY_PROPERTY, lzma2));

            NVectorSink sink;
            const NOrderedPool::NStep write = NZstdEncoder(level).Encode(sample, 0, true, sink);
            write();
            Write(root + QStringLiteral("/NZstdFuzz"), name, sink.GetBytes());
        }
    }

    // There are no encoders for these. Noise is a good start, because almost any data means something to them.
    const QStringList others{ QStringLiteral("NPpmd7Fuzz"), QStringLiteral("NPpmd8Fuzz"), QStringLiteral("NRar2Fuzz"), QStringLiteral("NRar3Fuzz"), QStringLiteral("NRar5Fuzz") };
    for(const QString& other : others)
    {
        constexpr int NOISE_COUNT = 16;
        for(int index = 0; index < NOISE_COUNT; index++)
        {
            const std::vector<quint8> noise = MakeNoise(random, 64U << (index % 6));
            Write(root + QLatin1Char('/') + other, QStringLiteral("noise%1").arg(index), noise);
        }
    }

    MakeArchives(root, samples[2], samples[4]);
    MakeRarArchives(root, samples[3]);
    MakeNtfsImage(root, samples[2]);
    return 0;
}
