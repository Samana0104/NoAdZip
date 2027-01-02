#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

#include "N7zWriter.h"
#include "NAacWriter.h"
#include "NAdxWriter.h"
#include "NAesCryptWriter.h"
#include "NAlzWriter.h"
#include "NAppleArchiveWriter.h"
#include "NArchiveError.h"
#include "NArchiveHub.h"
#include "NBootWriter.h"
#include "NBrotliEncoder.h"
#include "NBzip2Encoder.h"
#include "NCompactProWriter.h"
#include "NCpioWriter.h"
#include "NCrc32.h"
#include "NCriWriter.h"
#include "NDeflateEncoder.h"
#include "NEaPackWriter.h"
#include "NEggWriter.h"
#include "NFatWriter.h"
#include "NFirmwareWriter.h"
#include "NFlacWriter.h"
#include "NFloppyWriter.h"
#include "NFmodWriter.h"
#include "NFormatRegistry.h"
#include "NFuzzArchive.h"
#include "NGameCubeWriter.h"
#include "NGameMakerWriter.h"
#include "NGodotWriter.h"
#include "NGravityWriter.h"
#include "NHfsWriter.h"
#include "NLzmaPacker.h"
#include "NMacWrapWriter.h"
#include "NMaxisWriter.h"
#include "NMfsWriter.h"
#include "NMonkeyWriter.h"
#include "NMp4Writer.h"
#include "NMpegWriter.h"
#include "NOggWriter.h"
#include "NOpusPacker.h"
#include "NParamWriter.h"
#include "NPsarcWriter.h"
#include "NShortenWriter.h"
#include "NSpikeWriter.h"
#include "NStuffItWriter.h"
#include "NSuperWriter.h"
#include "NSwitchWriter.h"
#include "NTarWriter.h"
#include "NTtaWriter.h"
#include "NUbiWriter.h"
#include "NUnrealWriter.h"
#include "NVectorSink.h"
#include "NVirtualDiskWriter.h"
#include "NVolumeWriter.h"
#include "NWavpackWriter.h"
#include "NWwiseWriter.h"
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

// The parts of sound files that count from the highest byte
QByteArray ToBigBytes(quint64 number, qsizetype size)
{
    QByteArray bytes(size, '\0');
    for(qsizetype index = size - 1; index >= 0; index--)
    {
        bytes[index] = static_cast<char>(number);
        number >>= 8;
    }
    return bytes;
}

QByteArray ToBytes(quint64 number, qsizetype size)
{
    std::array<char, sizeof(quint64)> bytes;
    qToLittleEndian(number, bytes.data());
    return { bytes.data(), size };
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
    write(NTarWriter(), QStringLiteral("NStreamFormatFuzz"));
    write(NAppleArchiveWriter(), QStringLiteral("NStreamFormatFuzz"));
    write(NCpioWriter(), QStringLiteral("NStreamFormatFuzz"));
    write(NStuffItWriter(), QStringLiteral("NStuffItFormatFuzz"));
    write(NCompactProWriter(), QStringLiteral("NCompactProFormatFuzz"));
    const QByteArray zlib = qCompress(QByteArray(100, 'a')).sliced(sizeof(quint32));
    const auto makeChunk = [](const char method, const int size, const QByteArray& data)
    {
        const QByteArray chunk = QByteArrayLiteral("pbz") + method + ToBigBytes(1024 * 1024, 8) + ToBigBytes(static_cast<quint64>(size), 8) + ToBigBytes(static_cast<quint64>(data.size()), 8) + data;
        return chunk;
    };
    const QString streams = root + QStringLiteral("/NStreamFormatFuzz");
    WriteBytes(streams, QStringLiteral("chunk-zlib"), makeChunk('z', 100, zlib));
    WriteBytes(streams, QStringLiteral("chunk-lz4"), makeChunk('4', 20, QByteArray::fromHex("1F610100005061616161 61")));
    WriteBytes(streams, QStringLiteral("chunk-lz4-blocks"), makeChunk('4', 20, QByteArrayLiteral("bv41") + ToBytes(20, 4) + ToBytes(11, 4) + QByteArray::fromHex("1F610100005061616161 61") + "bv4$"));
    WriteBytes(streams, QStringLiteral("chunk-bitmap"), QByteArray::fromHex("70627a620000000000400000000000000000009400000000000000495a424d093f000094000026000028000028000068656c6c6f206865776f72642c2068656c6f2120776f72062545638793346f0000f4cf3d1d1000ce3ffffcf3cf3f0000060000000000"));
}

// What a disc for the GameCube needs besides its files: a header, and two programs that do nothing
QList<NPackItem> MakeDiscStart()
{
    constexpr qsizetype HEADER_SIZE = 0x440;
    constexpr qsizetype MAGIC_START = 0x1C;
    constexpr qsizetype PROGRAM_SIZE = 0x100;
    QByteArray header(HEADER_SIZE, '\0');
    header.replace(MAGIC_START, 4, QByteArray::fromHex("C2339F3D"));
    const QByteArray program(PROGRAM_SIZE, '\0');
    QList<NPackItem> items{ NPackItem::Make(QStringLiteral("boot.bin"), header), NPackItem::Make(QStringLiteral("apploader.img"), program), NPackItem::Make(QStringLiteral("main.dol"), program) };
    items[0].slot = QStringLiteral("discHeader");
    items[1].slot = QStringLiteral("loader");
    items[2].slot = QStringLiteral("program");
    return items;
}

// Two lists of the Unreal Engine with one file each, and the data behind the list: one is stored, one is packed with Oodle
void MakeUnrealStores(const QString& root)
{
    constexpr quint32 HEADER_SIZE = 144;
    constexpr quint32 BLOCK_SIZE = 65536;
    constexpr quint32 BLOCK_ITEM_SIZE = 12;
    constexpr quint32 METHOD_NAME_SIZE = 32;
    constexpr quint32 NO_INDEX = 0xFFFFFFFF;
    const QByteArray stored = QByteArrayLiteral("small");
    // One chunk: eight plain bytes, then stored arrays with one literal, one command, no distance, and one length, and a byte with other bits
    constexpr quint32 OODLE_SIZE = 126;
    const QByteArray oodle = QByteArray::fromHex("8C06 000016 880014") + "abcdefgh" + QByteArray::fromHex("800141 80013D 8000 800164 80");
    const auto number = [](quint32 value)
    {
        std::array<char, sizeof(quint32)> bytes;
        qToLittleEndian(value, bytes.data());
        return QByteArray(bytes.data(), bytes.size());
    };
    const auto text = [&number](const QByteArray& value)
    {
        return number(static_cast<quint32>(value.size()) + 1) + value + '\0';
    };
    QByteArray folders = text("../../../") + number(1) + number(NO_INDEX) + number(NO_INDEX) + number(NO_INDEX) + number(0);
    folders += number(1) + number(0) + number(NO_INDEX) + number(0) + number(1) + text("a.txt");
    for(const bool isPacked : { false, true })
    {
        const QByteArray& data = isPacked ? oodle : stored;
        const quint32 size = isPacked ? OODLE_SIZE : static_cast<quint32>(stored.size());
        QByteArray list = QByteArrayLiteral("-==--==--==--==-") + number(5) + number(HEADER_SIZE) + number(1) + number(1) + number(BLOCK_ITEM_SIZE) + number(1) + number(METHOD_NAME_SIZE);
        list += number(BLOCK_SIZE) + number(static_cast<quint32>(folders.size())) + number(1);
        list = list.leftJustified(HEADER_SIZE, '\0') + QByteArray(BLOCK_ITEM_SIZE, 'i') + QByteArray(5, '\0') + QByteArray(4, '\0') + static_cast<char>(size);
        list += QByteArray(5, '\0') + number(static_cast<quint32>(data.size())).first(3) + number(size | (isPacked ? 1U << 24 : 0U)) + QByteArrayLiteral("Oodle").leftJustified(METHOD_NAME_SIZE, '\0');
        WriteBytes(root + QStringLiteral("/NUnrealStoreFormatFuzz"), isPacked ? QStringLiteral("oodle") : QStringLiteral("stored"), list + folders + data);
    }
    WriteBytes(root + QStringLiteral("/NOodleFuzz"), QStringLiteral("kraken"), number(OODLE_SIZE) + oodle);
}

// Each way to pack that the writers offer, with a few small files
void MakeImages(const QString& root, const std::vector<quint8>& text)
{
    const QByteArray content(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
    NPackItem link = NPackItem::Make(QStringLiteral("folder/link"), QByteArrayLiteral("a.txt"));
    link.linkTarget = QStringLiteral("a.txt");
    link.slot = NPackSlot::MAIN;
    const NPackMonitor monitor([](quint64)
                               {
                                   return true;
                               });
    const NPackInput input(monitor);
    const QTemporaryDir temp;
    const auto write = [&](const NArchiveWriter& writer, const QString& fuzzer, const QList<NPackItem>& items, bool hasBlocks, const QString& suffix = QString())
    {
        NPackJob job;
        job.suffix = suffix.isEmpty() ? writer.GetSuffixes().first() : suffix;
        job.items = items;
        QString choice;
        QStringList values{ QString() };
        const QList<NPackSlot> places = writer.GetSlots(job.suffix);
        for(const NPackSlot& place : places)
        {
            if(place.kind == NSlotKind::CHOICE)
            {
                choice = place.key;
                values = place.choices;
            }
        }
        for(const QString& value : values)
        {
            job.values = { { choice, value } };
            const QString path = temp.filePath(QStringLiteral("image"));
            {
                NFileWriter out(path);
                writer.Write(job, input, out);
                out.Commit();
            }
            QFile file(path);
            if(file.open(QIODevice::ReadOnly))
            {
                const QByteArray image = file.readAll();
                WriteBytes(root + QLatin1Char('/') + fuzzer, QStringLiteral("made") + suffix + value, hasBlocks ? NFuzzArchive::PackBlocks(image) : image);
            }
        }
    };
    QList<NPackItem> files{ NPackItem::Make(QStringLiteral("a.txt"), content), NPackItem::Make(QStringLiteral("folder/b"), QByteArrayLiteral("small")), NPackItem::Make(QStringLiteral("folder/empty"), QByteArray()) };
    for(NPackItem& file : files)
    {
        file.slot = NPackSlot::MAIN;
    }
    const QList<NPackItem> filesAndLink = files + QList<NPackItem>{ link };
    for(const auto& [kind, fuzzer] : { std::pair(NVolumeKind::XFS, "NXfsVolumeFuzz"), std::pair(NVolumeKind::BTRFS, "NBtrfsVolumeFuzz"), std::pair(NVolumeKind::ANDROID_EROFS, "NErofsVolumeFuzz"), std::pair(NVolumeKind::F2FS, "NF2fsVolumeFuzz"), std::pair(NVolumeKind::JFFS2, "NJffs2VolumeFuzz"), std::pair(NVolumeKind::UBIFS, "NUbifsVolumeFuzz"), std::pair(NVolumeKind::UFS, "NUfsVolumeFuzz"), std::pair(NVolumeKind::ZFS, "NZfsVolumeFuzz") })
    {
        write(NVolumeWriter(kind), QString::fromLatin1(fuzzer), filesAndLink, true);
    }
    write(NVolumeWriter(NVolumeKind::EXFAT), QStringLiteral("NExfatVolumeFuzz"), files, true);
    for(const QString& suffix : NVirtualDiskWriter().GetSuffixes())
    {
        write(NVirtualDiskWriter(), QStringLiteral("NVirtualDiskFormatFuzz"), files, true, suffix);
    }
    write(NUbiWriter(), QStringLiteral("NUbiFormatFuzz"), filesAndLink, true);
    write(NPsarcWriter(), QStringLiteral("NPsarcFormatFuzz"), files, false);
    QList<NPackItem> parts = files; // The packs of Chromium and Wwise want numbers, and no texts.
    for(qsizetype index = 0; index < parts.size(); index++)
    {
        parts[index].path = QStringLiteral("parts/%1.bin").arg(index + 1);
    }
    write(NUnrealWriter(), QStringLiteral("NUnrealFormatFuzz"), parts, false);
    write(NGodotWriter(), QStringLiteral("NGodotFormatFuzz"), parts, false);
    write(NGameCubeWriter(), QStringLiteral("NGameCubeFormatFuzz"), files + MakeDiscStart(), false);
    write(NCriWriter(), QStringLiteral("NCriFormatFuzz"), files, false);
    write(NSpikeWriter(), QStringLiteral("NSpikeFormatFuzz"), files, false);
    write(NEaPackWriter(), QStringLiteral("NEaPackFormatFuzz"), files, false);
    write(NSwitchWriter(), QStringLiteral("NSwitchFormatFuzz"), files, false);
    write(NGravityWriter(), QStringLiteral("NGravityFormatFuzz"), files, false);
    QList<NPackItem> single{ NPackItem::Make(QStringLiteral("a.txt"), content) };
    single.first().slot = NPackSlot::MAIN;
    for(const QString& suffix : NMacWrapWriter().GetSuffixes())
    {
        write(NMacWrapWriter(), QStringLiteral("NMacWrapFormatFuzz"), single, false, suffix);
    }
    const QList<NPackItem> flat{ files.first() }; // Some old disks have no folders.
    write(NVolumeWriter(NVolumeKind::AMIGA), QStringLiteral("NAmigaVolumeFuzz"), files, true);
    for(const QString& suffix : NVolumeWriter(NVolumeKind::COMMODORE).GetSuffixes())
    {
        write(NVolumeWriter(NVolumeKind::COMMODORE), QStringLiteral("NCommodoreVolumeFuzz"), flat, true, suffix);
    }
    write(NHfsWriter(), QStringLiteral("NHfsFormatFuzz"), filesAndLink, true);
    write(NMfsWriter(), QStringLiteral("NHfsFormatFuzz"), flat, true, QStringLiteral("mfs"));
    for(const QString& suffix : { QStringLiteral("mbr"), QStringLiteral("gpt") })
    {
        write(NFatWriter(), QStringLiteral("NPartitionFormatFuzz"), files, true, suffix);
    }
    for(const QString& suffix : NFloppyWriter().GetSuffixes())
    {
        write(NFloppyWriter(), QStringLiteral("NFloppyFormatFuzz"), flat, false, suffix);
    }
    QList<NPackItem> images{ NPackItem::Make(QStringLiteral("system.img"), content) };
    images.first().slot = NPackSlot::MAIN;
    write(NSuperWriter(), QStringLiteral("NSuperFormatFuzz"), images, false);
    QList<NPackItem> bootParts;
    for(const QString& name : { QStringLiteral("kernel"), QStringLiteral("ramdisk"), QStringLiteral("dtb") })
    {
        bootParts.push_back(NPackItem::Make(name, QByteArrayLiteral("data")));
        bootParts.back().slot = name;
    }
    bootParts.push_back(NPackItem::Make(QStringLiteral("boot.txt"), QByteArrayLiteral("version: 2\ncommand: a\n")));
    bootParts.back().slot = QStringLiteral("bootSettings");
    write(NBootWriter(), QStringLiteral("NBootFormatFuzz"), bootParts, false);
    QList<NPackItem> numbers = files;
    for(qsizetype index = 0; index < numbers.size(); index++)
    {
        numbers[index].path = QStringLiteral("00b2d882/00000000-%1").arg(index, 16, 16, QLatin1Char('0'));
    }
    write(NMaxisWriter(), QStringLiteral("NMaxisFormatFuzz"), numbers, false);
    write(NMaxisWriter(), QStringLiteral("NJaiFormatFuzz"), numbers, false);
    // ICU wants all files in one folder.
    QList<NPackItem> tables{ NPackItem::Make(QStringLiteral("icudt74l/root.res"), content), NPackItem::Make(QStringLiteral("icudt74l/ko.res"), QByteArrayLiteral("small")) };
    for(NPackItem& file : tables)
    {
        file.slot = NPackSlot::MAIN;
    }
    write(NGameMakerWriter(), QStringLiteral("NGameMakerFormatFuzz"), tables, false);
    write(NGameMakerWriter(), QStringLiteral("NIcuFormatFuzz"), tables, false);
    write(NFirmwareWriter(), QStringLiteral("NFirmwareFormatFuzz"), files, false);
    NPackItem table = NPackItem::Make(QStringLiteral("param.csv"), QByteArrayLiteral("key,value,type,size\nTITLE,Game,text,128\nPARENTAL_LEVEL,5,number,4\n"));
    table.slot = QStringLiteral("tables");
    write(NParamWriter(), QStringLiteral("NParamFormatFuzz"), { table }, false);

    // Nothing here can make ReFS. This is only a boot sector.
    QByteArray boot = QByteArrayLiteral("\0\0\0ReFS\0\0\0\0\0\0\0\0\0FSRS").leftJustified(64 * 1024, '\0');
    WriteBytes(root + QStringLiteral("/NRefsVolumeFuzz"), QStringLiteral("boot"), NFuzzArchive::PackBlocks(boot));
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
    const bool isMade = QProcess::execute(mkntfs, options) == 0 && QProcess::execute(ntfscp, { QStringLiteral("-f"), image, temp.filePath(QStringLiteral("text")), QStringLiteral("text.txt") }) == 0 && QProcess::execute(ntfscp, { QStringLiteral("-f"), image, temp.filePath(QStringLiteral("small")), QStringLiteral("small.txt") }) == 0;
    if(!isMade)
    {
        qFatal("cannot make the NTFS image");
    }
    WriteBytes(dir, QStringLiteral("made"), NFuzzArchive::PackImage(ReadBytes(image)));
}

// Files of games and programs that no writer makes, each with very little in it
void MakeGameFiles(const QString& root)
{
    // Chromium: version 5, then the numbers and the places of two texts, and the end
    const QByteArray pak = ToBytes(5, 4) + ToBytes(1, 4) + ToBytes(2, 2) + ToBytes(0, 2) + ToBytes(7, 2) + ToBytes(30, 4) + ToBytes(9, 2) + ToBytes(35, 4) + ToBytes(0, 2) + ToBytes(40, 4) + QByteArrayLiteral("firstother");
    WriteBytes(root + QStringLiteral("/NChromiumFormatFuzz"), QStringLiteral("made"), pak);

    const auto wide = [](quint32 number)
    {
        return ToBytes(number, 4) + ToBytes(0, 4);
    };
    // Maxis: an older pack with one file, packed with RefPack
    const QByteArray packed = ToBytes(20, 4) + QByteArray::fromHex("10FB 000012 1702") + QByteArrayLiteral("abc") + QByteArray::fromHex("1002 FC 000000 00");
    WriteBytes(root + QStringLiteral("/NMaxisFormatFuzz"), QStringLiteral("old"), (QByteArrayLiteral("DBPF") + ToBytes(1, 4) + ToBytes(1, 4)).leftJustified(32, '\0') + ToBytes(7, 4) + ToBytes(1, 4) + ToBytes(96, 4) + ToBytes(20, 4) + QByteArray(48, '\0') + ToBytes(1, 4) + ToBytes(2, 4) + ToBytes(3, 4) + ToBytes(116, 4) + ToBytes(20, 4) + packed);

    // id Tech: a header, one file, the names, and the data
    constexpr quint32 HEADER_SIZE = 0x80;
    constexpr quint32 ITEM_SIZE = 144;
    constexpr quint32 NAMES_START = HEADER_SIZE + ITEM_SIZE;
    constexpr quint32 TABLE_START = 0x24;
    const QByteArray names = wide(2) + wide(0) + wide(5) + QByteArrayLiteral("kind\0name\0\0\0");
    const quint32 wordsStart = NAMES_START + static_cast<quint32>(names.size());
    QByteArray head = (QByteArrayLiteral("IDCL") + ToBytes(12, 4)).leftJustified(TABLE_START, '\0') + ToBytes(1, 4) + ToBytes(0, 4) + ToBytes(0, 4) + ToBytes(2, 4) + wide(0) + wide(0);
    head += wide(NAMES_START) + wide(wordsStart) + wide(HEADER_SIZE) + wide(0) + wide(wordsStart);
    const QByteArray item = (QByteArray(56, '\0') + wide(wordsStart + 16) + wide(5) + wide(5)).leftJustified(ITEM_SIZE, '\0');
    WriteBytes(root + QStringLiteral("/NIdTechFormatFuzz"), QStringLiteral("made"), head.leftJustified(HEADER_SIZE, '\0') + item + names + wide(0) + wide(1) + QByteArrayLiteral("small"));

    // HCA: the headers of two versions, and frames that start right
    constexpr qsizetype FRAME_SIZE = 64;
    const QByteArray frame = QByteArray::fromHex("FFFF 1000 7A48 D159 E26A F37B 8C9D AEBF").leftJustified(FRAME_SIZE, '\x35');
    const QByteArray format = QByteArrayLiteral("fmt\0") + QByteArray::fromHex("02 00BB80 00000003 0080 0080 636F6D70 0040 01 0F 01 00");
    for(const auto& [name, version, rest] : { std::tuple("plain", "0200", "80 80 00 00 00 00"), std::tuple("groups", "0200", "80 40 20 04 00 00"), std::tuple("new", "0300", "80 40 20 04 01 00") })
    {
        const QByteArray start = QByteArrayLiteral("HCA\0") + QByteArray::fromHex(version) + QByteArray::fromHex("0030") + format + QByteArray::fromHex(rest);
        WriteBytes(root + QStringLiteral("/NHcaFormatFuzz"), QString::fromLatin1(name), start.leftJustified(0x30, '\0') + frame + frame + frame);
    }
}

// Setup programs of Inno Setup with one file. The checksums are 0, because fuzzers do not check them.
void MakeInnoPrograms(const QString& root)
{
    const auto zeros = [](qsizetype size)
    {
        return QByteArray(size, '\0');
    };
    const auto makeBlock = [](const QByteArray& data, qsizetype numberSize)
    {
        return ToBytes(0, 4) + (ToBytes(static_cast<quint32>(data.size() + 4), 4)).leftJustified(numberSize + 1, '\0') + ToBytes(0, 4) + data;
    };
    const QByteArray one = ToBytes(1, 4);
    const QByteArray code = QByteArray::fromHex("E8 10000000 90 E9 F0FFFFFF 9090909090");
    const quint32 codeSize = static_cast<quint32>(code.size());
    const QByteArray times = zeros(8 + 8); // the time and the version of the file
    const QByteArray chunk = QByteArrayLiteral("zlb\x1A") + code;
    const QByteArray sizes = ToBytes(codeSize, 8) + ToBytes(codeSize, 8);

    // The names of the script and its numbers are empty. What matters is how many of them there are.
    const QByteArray oldHeader = zeros(32 * 4 + 32 + 7 * 4) + one + one + zeros(28 + 20 + 8 + 1 + 28 + 8) + one + zeros(5) + ToBytes(1, 1) + zeros(2 + 2 + 8 + 6);
    const QByteArray oldFile = zeros(4) + ToBytes(7, 4) + QByteArrayLiteral("{app}\\a") + zeros(8 * 4 + 20 + 4 + 4 + 8 + 2 + 4 + 1);
    const QByteArray oldPlace = zeros(8 + 4 + 8) + sizes + zeros(20) + times + ToBytes(1 << 4, 2);
    const QByteArray newHeader = zeros(43 * 4 + 8 * 4) + one + one + zeros(28 + 20 + 10 + 27 + 8) + one + zeros(6) + ToBytes(1, 1) + zeros(2 + 8 + 8);
    const QByteArray newFile = zeros(4) + ToBytes(14, 4) + QByteArray("{\0a\0p\0p\0}\0\\\0a\0", 14) + zeros(14 * 4 + 33 + 20 + 4 + 4 + 8 + 2 + 8 + 1);
    const QByteArray newPlace = zeros(8 + 8 + 8) + sizes + zeros(32) + times + ToBytes(1 << 2, 1);

    const QByteArray magic = QByteArrayLiteral("MZrDlPtS\xCD\xE6\xD7{\x0B*");
    for(const bool isNew : { false, true })
    {
        const QByteArray version = (QByteArrayLiteral("Inno Setup Setup Data (") + (isNew ? "6.7.0)" : "5.5.7)")).leftJustified(64, '\0');
        const qsizetype numberSize = isNew ? 8 : 4;
        const QByteArray script = version + zeros(isNew ? 53 : 0) + makeBlock(isNew ? newHeader + newFile : oldHeader + oldFile, numberSize) + makeBlock(isNew ? newPlace : oldPlace, numberSize);
        const quint32 start = static_cast<quint32>(magic.size()) + 4 + (isNew ? 24 + 32 : 16 + 32);
        const QByteArray table = ToBytes(isNew ? 2 : 1, 4) + zeros(isNew ? 24 : 16) + ToBytes(start, static_cast<int>(numberSize)) + ToBytes(start + static_cast<quint32>(script.size()), static_cast<int>(numberSize));
        WriteBytes(root + QStringLiteral("/NInnoFormatFuzz"), isNew ? QStringLiteral("new") : QStringLiteral("old"), (magic + table).leftJustified(start, '\0') + script + chunk);
    }
}

// A compound file with these streams. All of them are in the sector table, none in the table for small streams.
QByteArray MakeCompound(const QMap<QString, QByteArray>& streams)
{
    constexpr qsizetype SECTOR_SIZE = 512;
    constexpr qsizetype NAME_SIZE = 64;
    constexpr qsizetype HEADER_NUMBERS = 109; // places for the sectors of the table
    constexpr quint32 NONE = 0xFFFFFFFF;
    constexpr quint32 CHAIN_END = 0xFFFFFFFE;
    struct NNode
    {
        QString path;
        QByteArray data;
        bool isFolder = true;
        quint32 child = NONE;
        quint32 next = NONE;
    };
    std::vector<NNode> nodes{ {} };
    const auto addNode = [&nodes](size_t parent, NNode node)
    {
        node.next = std::exchange(nodes[parent].child, static_cast<quint32>(nodes.size()));
        nodes.push_back(std::move(node));
    };
    for(const auto& [path, data] : streams.asKeyValueRange())
    {
        size_t parent = 0;
        const QString folder = path.section(QLatin1Char('/'), 0, -2);
        if(!folder.isEmpty())
        {
            auto found = std::ranges::find(nodes, folder, &NNode::path);
            if(found == nodes.end())
            {
                addNode(0, { folder, {} });
                found = std::prev(nodes.end());
            }
            parent = static_cast<size_t>(found - nodes.begin());
        }
        addNode(parent, { path, data, false });
    }

    std::vector<quint32> table;
    QByteArray sectors;
    const auto addSectors = [&](QByteArray data)
    {
        data.append((SECTOR_SIZE - data.size() % SECTOR_SIZE) % SECTOR_SIZE, '\0');
        const quint32 first = static_cast<quint32>(table.size());
        for(qsizetype offset = SECTOR_SIZE; offset <= data.size(); offset += SECTOR_SIZE)
        {
            table.push_back(offset == data.size() ? CHAIN_END : static_cast<quint32>(table.size()) + 1);
        }
        sectors += data;
        return first;
    };
    QByteArray directory;
    for(const NNode& node : nodes)
    {
        const QString name = node.path.section(QLatin1Char('/'), -1);
        const QByteArray letters(reinterpret_cast<const char*>(name.utf16()), (name.size() + 1) * 2);
        const quint32 start = node.data.isEmpty() ? CHAIN_END : addSectors(node.data);
        const char kind = directory.isEmpty() ? 5 : node.isFolder ? 1
                                                                  : 2;
        directory += letters + QByteArray(NAME_SIZE - letters.size(), '\0') + ToBytes(static_cast<quint32>(letters.size()), 2) + kind + '\1';
        directory += ToBytes(NONE, 4) + ToBytes(node.next, 4) + ToBytes(node.child, 4) + QByteArray(36, '\0');
        directory += ToBytes(start, 4) + ToBytes(static_cast<quint32>(node.data.size()), 4) + QByteArray(4, '\0');
    }
    const quint32 directoryStart = addSectors(directory);
    const quint32 tableStart = static_cast<quint32>(table.size());
    QByteArray numbers;
    for(const quint32 number : table)
    {
        numbers += ToBytes(number, 4);
    }
    const quint32 tableCount = static_cast<quint32>(numbers.size() / SECTOR_SIZE + 1);
    numbers.append(tableCount * SECTOR_SIZE - numbers.size(), '\xFF');

    // Magic, versions, sizes of the sectors (512 and 64), number of table sectors, start of the directory, largest small stream
    QByteArray file = QByteArray::fromHex("d0cf11e0a1b11ae1") + QByteArray(16, '\0') + QByteArray::fromHex("3e000300feff 0900 0600") + QByteArray(10, '\0');
    file += ToBytes(tableCount, 4) + ToBytes(directoryStart, 4) + QByteArray(8, '\0') + ToBytes(CHAIN_END, 4) + ToBytes(0, 4) + ToBytes(CHAIN_END, 4) + ToBytes(0, 4);
    for(quint32 index = 0; index < HEADER_NUMBERS; index++)
    {
        file += ToBytes(index < tableCount ? tableStart + index : NONE, 4);
    }
    return file + sectors + numbers;
}

QByteArray Deflate(const QByteArray& data)
{
    const std::vector<quint8> packed = NDeflateEncoder::Pack({ reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) }, 0, true, NPackLevel::BEST);
    return { reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()) };
}

// Small documents written by hand, with little more than what the readers look for
void MakeDocuments(const QString& root)
{
    const QString dir = root + QStringLiteral("/NCompoundFormatFuzz");
    const QByteArray text = QByteArray::fromHex("48006900 0d00"); // "Hi" and the end of the line

    // The first bytes of a Word document, its sizes and places, the text, and the table with one piece of text
    QByteArray word(0x600, '\0');
    word.replace(0, 4, QByteArray::fromHex("eca5c100"));
    word.replace(0x0A, 2, QByteArray::fromHex("0002"));
    word.replace(0x4C, 4, ToBytes(3, 4));
    word.replace(0x1A6, 4, ToBytes(21, 4));
    const QByteArray pieces = QByteArray::fromHex("02 10000000 00000000 03000000 0000 00060000 0000");
    // The list of modules: code page, name, offset of the text, end. The module itself is one part that is not packed.
    const QByteArray modules = QByteArray::fromHex("0300 02000000 e404 1a00 01000000 4d 3100 04000000 00000000 2100 00000000 2b00 00000000");
    const auto wrapMacros = [](const QByteArray& data)
    {
        return '\1' + ToBytes(static_cast<quint32>(data.size() - 1), 2) + data;
    };
    WriteBytes(dir, QStringLiteral("word"), MakeCompound({ { QStringLiteral("WordDocument"), word + text }, { QStringLiteral("1Table"), pieces }, { QStringLiteral("VBA/dir"), wrapMacros(modules) }, { QStringLiteral("VBA/M"), wrapMacros("Sub A()\r\nEnd Sub\r\n") } }));

    // The start, a sheet, two texts, the end; then the sheet with a text, a number, a formula and the end
    const QByteArray book = QByteArray::fromHex("0908 1000 00060500000000000000000000000000 8500 0a00 3d000000 0000 02 00 5331 fc00 1300 02000000 02000000 0200 00 4869 0300 00 616263 0a00 0000");
    const QByteArray sheet = QByteArray::fromHex("0908 1000 00061000000000000000000000000000 fd00 0a00 0000 0000 0000 01000000 0302 0e00 0000 0100 0000 000000000000f03f 0600 1600 0100 0000 0000 0000000000000040 0000 00000000 0000 0a00 0000");
    WriteBytes(dir, QStringLiteral("excel"), MakeCompound({ { QStringLiteral("Workbook"), book + sheet } }));

    // A document with a list of one slide, the slide with a text, the places of both, and the last edit
    const QByteArray slides = QByteArray::fromHex("0f00f00f 1c000000 0000f303 14000000 02000000 00000000 00000000 00010000 00000000");
    const QByteArray show = QByteArray::fromHex("0f00e803") + ToBytes(static_cast<quint32>(slides.size()), 4) + slides;
    const QByteArray slide = QByteArray::fromHex("0f00ee03 0e000000 0000a00f 06000000") + text;
    const quint32 placesStart = static_cast<quint32>(show.size() + slide.size());
    const QByteArray places = QByteArray::fromHex("00007217 0c000000 01002000 00000000") + ToBytes(static_cast<quint32>(show.size()), 4);
    const QByteArray edit = QByteArray::fromHex("0000f50f 1c000000 00000000 00000000 00000000") + ToBytes(placesStart, 4) + QByteArray(12, '\0');
    const QByteArray user = QByteArray::fromHex("0000f60f 14000000 14000000 5fc091e3") + ToBytes(placesStart + static_cast<quint32>(places.size()), 4) + QByteArray(8, '\0');
    WriteBytes(dir, QStringLiteral("powerpoint"), MakeCompound({ { QStringLiteral("PowerPoint Document"), show + slide + places + edit }, { QStringLiteral("Current User"), user } }));

    // A packed document with one paragraph and one picture
    const QByteArray header = QByteArrayLiteral("HWP Document File") + QByteArray(15, '\0') + QByteArray::fromHex("00000005 01000000") + QByteArray(216, '\0');
    const QByteArray info = QByteArray::fromHex("12004000 0100 0100");
    const QByteArray paragraph = ToBytes(67 | static_cast<quint32>(text.size()) << 20, 4) + text;
    WriteBytes(dir, QStringLiteral("hwp"), MakeCompound({ { QStringLiteral("FileHeader"), header }, { QStringLiteral("DocInfo"), Deflate(info) }, { QStringLiteral("BodyText/Section0"), Deflate(paragraph) }, { QStringLiteral("BinData/BIN0001.png"), Deflate(QByteArray(100, 'x')) } }));

    WriteBytes(root + QStringLiteral("/NRtfFormatFuzz"), QStringLiteral("made"), QByteArrayLiteral(R"({\rtf1\ansi\ansicpg1252{\fonttbl{\f0\fcharset129 Batang;}}\f0 Hi \u54620?\'b0\'a1\par{\header Top}{\pict\pngblip 89504e470d0a1a0a}{\pict\wmetafile8 \bin4 abcd}{\object\objemb{\*\objdata 0105000002000000080000005061636b61676500000000000000000004000000 02006100}}\trowd a\cell b\cell\row})"));
}

// Cabinets of InstallShield in an old and a new version, and setup programs with both kinds of lists
void MakeShieldFiles(const QString& root)
{
    constexpr qsizetype HEAD_SIZE = 20;
    constexpr qsizetype VOLUME_SIZE = 64;
    constexpr qsizetype LIST_SIZE = 0x276;
    const auto write = [&root](const QString& name, const QByteArray& data)
    {
        WriteBytes(root + QStringLiteral("/NShieldFormatFuzz"), name, data);
    };
    const QByteArray plain = QByteArray("InstallShield ").repeated(20);
    const QByteArray raw = qCompress(plain).sliced(6).chopped(4);
    const QByteArray block = ToBytes(static_cast<quint64>(raw.size()), 2) + raw;
    const auto makeCabinet = [&](const quint32 version, const QByteArray& table, const quint32 second, const QByteArray& data)
    {
        const qsizetype start = HEAD_SIZE + VOLUME_SIZE;
        QByteArray list(LIST_SIZE, '\0');
        list.replace(0x0C, 4, ToBytes(LIST_SIZE, 4));
        list.replace(0x14, 4, ToBytes(static_cast<quint64>(table.size()), 4));
        list.replace(0x1C, 4, ToBytes(1, 4));
        list.replace(0x28, 4, ToBytes(2, 4));
        list.replace(0x2C, 4, ToBytes(second, 4));
        const QByteArray volume = ToBytes(0, 8) + ToBytes(0, 4) + ToBytes(1, 4);
        const QByteArray cabinet = QByteArrayLiteral("ISc(") + ToBytes(version, 4) + ToBytes(0, 4) + ToBytes(static_cast<quint64>(start), 4) + ToBytes(static_cast<quint64>(list.size() + table.size()), 4) + volume.leftJustified(VOLUME_SIZE, '\0') + list + table + data;
        return cabinet;
    };
    const quint64 size = static_cast<quint64>(plain.size());
    const quint64 packed = static_cast<quint64>(block.size());
    constexpr quint64 OLD_ITEM = 58;
    constexpr quint64 OLD_DATA = HEAD_SIZE + VOLUME_SIZE + LIST_SIZE + 12 + OLD_ITEM * 2 + 8;
    const auto makeOld = [&](const quint16 flags, const quint64 offset, const quint64 packedSize)
    {
        const QByteArray item = ToBytes(12 + OLD_ITEM * 2, 4) + ToBytes(0, 4) + ToBytes(flags, 2) + ToBytes(size, 4) + ToBytes(packedSize, 4) + ToBytes(0, 4) + ToBytes(0x2A21, 4) + ToBytes(0, 4) + ToBytes(0, 8) + ToBytes(offset, 4);
        return item.leftJustified(OLD_ITEM, '\0');
    };
    const QByteArray oldTable = ToBytes(12 + OLD_ITEM * 2, 4) + ToBytes(12, 4) + ToBytes(12 + OLD_ITEM, 4) + makeOld(4, OLD_DATA, packed) + makeOld(4, OLD_DATA + packed, static_cast<quint64>(raw.size())) + QByteArrayLiteral("a.txt\0\0\0");
    const QByteArray oldCabinet = makeCabinet(0x01005000, oldTable, 0, block + raw);
    write(QStringLiteral("old"), oldCabinet);

    constexpr quint64 NEW_ITEM = 0x57;
    constexpr quint64 NEW_DATA = HEAD_SIZE + VOLUME_SIZE + LIST_SIZE + 4 + NEW_ITEM * 2 + 8;
    QByteArray mixed;
    for(const char letter : plain)
    {
        const quint8 sum = static_cast<quint8>(static_cast<quint8>(letter) + mixed.size() % 0x47);
        mixed += static_cast<char>(std::rotl(sum, 2) ^ 0xD5);
    }
    const auto makeNew = [&](const quint16 flags, const quint64 offset, const quint64 packedSize, const quint8 links)
    {
        const QByteArray item = ToBytes(flags, 2) + ToBytes(size, 8) + ToBytes(packedSize, 8) + ToBytes(offset, 8) + QByteArray(32, '\0') + ToBytes(4 + NEW_ITEM * 2, 4) + ToBytes(0, 2) + ToBytes(0, 4) + ToBytes(0x2A21, 4) + ToBytes(0, 4) + ToBytes(0, 8) + ToBytes(links, 1) + ToBytes(1, 2);
        return item.leftJustified(NEW_ITEM, '\0');
    };
    const QByteArray newTable = ToBytes(4 + NEW_ITEM * 2, 4) + makeNew(4, NEW_DATA, packed, 0) + makeNew(2, NEW_DATA + packed, size, 0) + QByteArrayLiteral("a.txt\0\0\0");
    write(QStringLiteral("new"), makeCabinet(0x0200044C, newTable, 4, block + mixed));
    const QByteArray linkTable = ToBytes(4 + NEW_ITEM * 2, 4) + makeNew(4, NEW_DATA, packed, 0) + makeNew(4, NEW_DATA, packed, 1) + QByteArrayLiteral("a.txt\0\0\0");
    write(QStringLiteral("link"), makeCabinet(0x0200044C, linkTable, 4, block));

    QByteArray program(512, '\0');
    program.replace(0, 2, "MZ");
    program.replace(60, 4, ToBytes(64, 4));
    program.replace(64, 4, "PE");
    program.replace(68, 4, ToBytes(0x1014C, 4));
    program.replace(84, 2, ToBytes(224, 2));
    program.replace(88, 2, ToBytes(0x10B, 2));
    program.replace(328, 8, ToBytes(256, 4) + ToBytes(256, 4));
    write(QStringLiteral("text"), program + QByteArrayLiteral("data1.cab\0disk1\\data1.cab\0001.0\0") + QByteArray::number(oldCabinet.size()) + '\0' + oldCabinet);
    write(QStringLiteral("marked"), program + QByteArrayLiteral("InstallShield\0") + ToBytes(1, 2) + QByteArray(30, '\0') + QByteArray("a.txt").leftJustified(260, '\0') + ToBytes(6, 4) + ToBytes(0, 4) + ToBytes(size, 4) + QByteArray(40, '\0') + plain);
    write(QStringLiteral("stream"), program + QByteArrayLiteral("ISSetupStream\0") + ToBytes(1, 2) + ToBytes(4, 4) + QByteArray(26, '\0') + ToBytes(2, 4) + ToBytes(2, 4) + ToBytes(0, 2) + ToBytes(size, 4) + ToBytes(0, 8) + ToBytes(0, 2) + QByteArray(24, '\0') + QByteArrayLiteral("a\0") + plain);
}

// Encrypted partitions, a part of a group of volumes, and a part of a RAID. The data itself is missing.
void MakeWrappedDisks(const QString& root)
{
    constexpr qsizetype SECTOR = 512;
    constexpr qsizetype DATA_SIZE = 128 * 1024;
    const auto write = [&root](const QString& name, QByteArray image)
    {
        image.resize(DATA_SIZE * 2, '\0');
        WriteBytes(root + QStringLiteral("/NWrappedFormatFuzz"), name, NFuzzArchive::PackBlocks(image));
    };
    const auto name = [](const char* text)
    {
        return QByteArray(text).leftJustified(32, '\0');
    };
    const QByteArray slot = ToBigBytes(0x00AC71F3, 4) + ToBigBytes(1, 4) + QByteArray(32, 's') + ToBigBytes(8, 4) + ToBigBytes(4, 4);
    write(QStringLiteral("luks1"), QByteArrayLiteral("LUKS\xBA\xBE") + ToBigBytes(1, 2) + name("aes") + name("xts-plain64") + name("sha256") + ToBigBytes(64, 4) + ToBigBytes(64, 4) + QByteArray(52, 'd') + ToBigBytes(1, 4) + QByteArray(40, 'u') + slot.repeated(8));

    const QByteArray notes = R"({"keyslots":{"0":{"type":"luks2","key_size":64,"af":{"type":"luks1","stripes":4,"hash":"sha256"},"area":{"type":"raw","offset":"32768","size":"4096","encryption":"aes-xts-plain64","key_size":64},"kdf":{"type":"argon2id","time":1,"memory":64,"cpus":1,"salt":"c2FsdHNhbHQ="}},"1":{"type":"luks2","key_size":64,"af":{"type":"luks1","stripes":4,"hash":"sha256"},"area":{"type":"raw","offset":"32768","size":"4096","encryption":"aes-cbc-essiv:sha256","key_size":32},"kdf":{"type":"pbkdf2","hash":"sha256","iterations":1,"salt":"c2FsdHNhbHQ="}}},"segments":{"0":{"type":"crypt","offset":"65536","size":"dynamic","iv_tweak":"0","encryption":"aes-xts-plain64","sector_size":4096}},"digests":{"0":{"type":"pbkdf2","keyslots":["0","1"],"segments":["0"],"hash":"sha256","iterations":1,"salt":"c2FsdHNhbHQ=","digest":"c2FsdHNhbHRzYWx0c2FsdA=="}}})";
    write(QStringLiteral("luks2"), (QByteArrayLiteral("LUKS\xBA\xBE") + ToBigBytes(2, 2) + ToBigBytes(16384, 8)).leftJustified(4096, '\0') + notes);

    const QByteArray group = R"(vg { id = "g-1" extent_size = 8 physical_volumes { pv0 { id = "aaaa-aaaaaaaaaaaaaaaaaaaaaaaaaaaa" pe_start = 16 } } logical_volumes {
a { id = "1" status = ["READ", "VISIBLE"] segment_count = 2 segment1 { start_extent = 0 extent_count = 1 type = "striped" stripe_count = 1 stripes = ["pv0", 0] } segment2 { start_extent = 1 extent_count = 2 type = "striped" stripe_size = 8 stripes = ["pv0", 0, "pv0", 2] } }
b { status = ["VISIBLE"] segment_count = 1 segment1 { start_extent = 0 extent_count = 1 type = "raid1" raids = ["a", "a"] } } } } # end
)";
    const QByteArray label = QByteArrayLiteral("LABELONE") + ToBytes(1, 8) + ToBytes(0, 4) + ToBytes(32, 4) + QByteArrayLiteral("LVM2 001") + QByteArray(32, 'a') + ToBytes(DATA_SIZE, 8) + ToBytes(8192, 8) + ToBytes(0, 8) + ToBytes(0, 8) + ToBytes(0, 8) + ToBytes(4096, 8) + ToBytes(4096, 8) + QByteArray(16, '\0');
    const QByteArray area = ToBytes(0, 4) + QByteArrayLiteral(" LVM2 x[5A%r0N*>") + ToBytes(1, 4) + ToBytes(4096, 8) + ToBytes(4096, 8) + ToBytes(SECTOR, 8) + ToBytes(static_cast<quint64>(group.size()), 8);
    write(QStringLiteral("lvm"), (QByteArray(SECTOR, '\0') + label).leftJustified(4096, '\0') + area.leftJustified(SECTOR, '\0') + group);

    QByteArray raid(4096 + 256, '\0');
    raid.replace(4096, 8, ToBytes(0xA92B4EFC, 4) + ToBytes(1, 4));
    raid.replace(4096 + 72, 4, ToBytes(1, 4));
    raid.replace(4096 + 92, 4, ToBytes(2, 4));
    raid.replace(4096 + 128, 16, ToBytes(16, 8) + ToBytes(100, 8));
    write(QStringLiteral("raid"), raid);

    const auto entry = [](quint64 kind, quint64 value, const QByteArray& data)
    {
        return ToBytes(static_cast<quint64>(data.size()) + 8, 2) + ToBytes(kind, 2) + ToBytes(value, 2) + ToBytes(1, 2) + data;
    };
    for(const quint64 method : { 0x8000, 0x8003, 0x8004 })
    {
        const QByteArray locked(12 + 16 + 12 + 64, 'l');
        const QByteArray lock = QByteArray(16, 'i') + ToBytes(0, 8) + ToBytes(0, 2) + ToBytes(0x2000, 2) + entry(0, 3, ToBytes(0, 4) + QByteArray(16, 's')) + entry(0, 5, locked.first(12 + 16 + 12 + 32));
        const QByteArray entries = entry(2, 8, lock) + entry(3, 5, locked) + entry(15, 15, ToBytes(0x11000, 8) + ToBytes(0x2000, 8));
        const QByteArray head = QByteArrayLiteral("-FVE-FS-") + ToBytes(0, 2) + ToBytes(2, 2) + ToBytes(0, 4) + ToBytes(DATA_SIZE, 8) + ToBytes(0, 4) + ToBytes(16, 4) + ToBytes(4096, 8) + ToBytes(0x18000, 8) + ToBytes(0x19000, 8) + ToBytes(0x11000, 8);
        const QByteArray list = (ToBytes(static_cast<quint64>(entries.size()) + 48, 4) + ToBytes(1, 4)).leftJustified(36, '\0') + ToBytes(method, 4) + ToBytes(0, 8);
        QByteArray sector = QByteArrayLiteral("\xEB\x58\x90-FVE-FS-") + ToBytes(SECTOR, 2) + ToBytes(8, 1);
        sector = sector.leftJustified(160, '\0') + QByteArray::fromHex("3bd66749292ed84a8399f6a339e3d001") + ToBytes(4096, 8);
        write(QStringLiteral("bitlocker-%1").arg(method), sector.leftJustified(4096, '\0') + head + list + entries);
    }
    WriteBytes(root + QStringLiteral("/NVeraFormatFuzz"), QStringLiteral("made"), NFuzzArchive::PackBlocks(QByteArray(DATA_SIZE * 2, 'a')));
}

// Pages with text, pictures of several kinds, and an attached file. The list of the objects is missing, so that readers look for them.
void MakePdfFiles(const QString& root)
{
    const QByteArray jbig2Page = ToBytes(0, 4) + QByteArray::fromHex("30 00 01 00000013 00000010 00000010 00000000 00000000 00 0000");
    const QByteArray region = QByteArray::fromHex("00000010 00000010 00000000 00000000 00");
    const QByteArray places = QByteArray::fromHex("03ff fdff 02fe fefe");
    const QByteArray points = QByteArray::fromHex("00000001 26 00 01 0000002a") + region + QByteArray(1, '\0') + places + QByteArray(16, 'a');
    const QByteArray letters = QByteArray::fromHex("00000002 00 01 01 00000024 0000") + places + QByteArray::fromHex("00000001 00000001") + QByteArray(18, 'b');
    const QByteArray text = QByteArray::fromHex("00000003 06 20 02 01 00000029 ") + region + QByteArray::fromHex("0010 00000002") + QByteArray(18, 'c');
    const QByteArray jbig2 = jbig2Page + points + letters + text;
    WriteBytes(root + QStringLiteral("/NJbig2Fuzz"), QStringLiteral("made"), jbig2);

    const QByteArray fax = QByteArray::fromHex("26a0b5a8f0e5f0010010 01");
    for(const char kind : { '\0', '\1', '\2' })
    {
        WriteBytes(root + QStringLiteral("/NFaxFuzz"), QStringLiteral("made-%1").arg(static_cast<int>(kind)), kind + ToBytes(16, 2) + ToBytes(4, 2) + fax);
    }

    int count = 0;
    const auto object = [&count](const QByteArray& value, const QByteArray& stream = {})
    {
        count++;
        QByteArray all = QByteArray::number(count) + " 0 obj\n" + value;
        all += stream.isEmpty() ? QByteArray() : "\nstream\n" + stream + "\nendstream";
        return all + "\nendobj\n";
    };
    const auto picture = [&object](const QByteArray& entries, const QByteArray& data)
    {
        QByteArray all = object("<</Type/XObject/Subtype/Image/Width 16/Height 4/BitsPerComponent 1/ColorSpace/DeviceGray/Length " + QByteArray::number(data.size()) + entries + ">>", data);
        return all;
    };
    const QByteArray content = "BT /F1 12 Tf 10 20 Td (Hi) Tj [(a) -500 <4142>] TJ T* (b) ' ET q 1 0 0 1 0 0 cm /P1 Do Q";
    QByteArray pdf = "%PDF-1.7\n" + object("<</Type/Catalog/Pages 2 0 R/Names<</EmbeddedFiles<</Names[(a) 11 0 R]>>>>>>");
    pdf += object("<</Type/Pages/Count 1/Kids[3 0 R]/Resources<</Font<</F1 5 0 R/F2 13 0 R>>/XObject<</P1 6 0 R/P2 7 0 R/P3 8 0 R/P4 9 0 R>>>>>>");
    pdf += object("<</Type/Page/Parent 2 0 R/Contents 4 0 R>>");
    pdf += object("<</Filter/ASCIIHexDecode/Length " + QByteArray::number(content.size() * 2) + ">>", content.toHex());
    pdf += object("<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding<</BaseEncoding/WinAnsiEncoding/Differences[65/alpha/uni0042]>>>>");
    pdf += picture("/Filter/JBIG2Decode", jbig2);
    pdf += picture("/Filter/CCITTFaxDecode/DecodeParms<</K -1/Columns 16/Rows 4>>", fax);
    pdf += picture("/Filter[/ASCII85Decode/LZWDecode]/Mask[0 0]", "J,g]g3$]7K!!~>");
    pdf += object("<</Subtype/Image/Width 2/Height 2/BitsPerComponent 8/ColorSpace[/Separation/Spot/DeviceCMYK 12 0 R]/Filter/RunLengthDecode/SMask 7 0 R/Length 4>>", "\xFD"
                                                                                                                                                                       "a\x80 ");
    pdf += object("<</Type/EmbeddedFile/Length 5>>", "hello");
    pdf += object("<</Type/Filespec/F(a.txt)/EF<</F 10 0 R>>>>");
    pdf += object("<</FunctionType 4/Domain[0 1]/Range[0 1 0 1 0 1 0 1]/Length 40>>", "{dup 0.5 gt{1 exch sub}{2 mul}ifelse 0 0 0}");
    pdf += object("<</Type/Font/Subtype/Type0/BaseFont/A/Encoding/Identity-H/DescendantFonts[14 0 R]/ToUnicode 15 0 R>>");
    pdf += object("<</Type/Font/Subtype/CIDFontType2/BaseFont/A/CIDSystemInfo<</Registry(Adobe)/Ordering(Korea1)/Supplement 1>>/W[1[500 600]3 9 700]>>");
    pdf += object("<</Length 90>>", "1 begincodespacerange <0000><FFFF> endcodespacerange 1 beginbfrange <0001><0009><0041> endbfrange");
    WriteBytes(root + QStringLiteral("/NPdfFormatFuzz"), QStringLiteral("made"), pdf + "trailer<</Root 1 0 R/Info<</Title(a)>>>>\n%%EOF\n");
}

// A list of values in an Outlook data file: a heap with the head of the list, the list, and the values
QByteArray MakeOutlookValues(const std::vector<std::pair<quint32, QByteArray>>& values)
{
    constexpr qsizetype HEAP_HEAD = 12;
    constexpr quint32 FIRST_VALUE = 3; // the head and the list come before it
    constexpr unsigned KIND_BITS = 5;
    QByteArray list;
    QByteArray data;
    QByteArray places;
    const qsizetype listStart = HEAP_HEAD + 8;
    const qsizetype dataStart = listStart + static_cast<qsizetype>(values.size()) * 8;
    quint32 index = FIRST_VALUE;
    for(const auto& [tag, value] : values)
    {
        list += ToBytes(tag >> 16, 2) + ToBytes(tag & 0xFFFF, 2) + ToBytes(index << KIND_BITS, 4);
        data += value;
        places += ToBytes(static_cast<quint64>(dataStart + data.size()), 2);
        index++;
    }
    const QByteArray heap = QByteArray::fromHex("ECBC 20000000 00000000") + QByteArray::fromHex("B5020600 40000000") + list + data;
    const QByteArray map = ToBytes(values.size() + 2, 2) + ToBytes(0, 2) + ToBytes(static_cast<quint64>(HEAP_HEAD), 2) + ToBytes(static_cast<quint64>(listStart), 2) + ToBytes(static_cast<quint64>(dataStart), 2) + places;
    return ToBytes(static_cast<quint64>(heap.size()) + 2, 2) + heap + map;
}

// An Outlook data file with a folder, a mail in it, and a file and another mail in the mail
QByteArray MakeOutlookFile()
{
    constexpr quint32 TEXT = 0x001F;
    constexpr qsizetype HEAD_SIZE = 564;
    constexpr qsizetype PAGE_SIZE = 512;
    constexpr qsizetype ALIGNMENT = 64;
    constexpr qsizetype TAIL_SIZE = 16;
    const auto wide = [](const char* text)
    {
        const QString string = QString::fromLatin1(text);
        return QByteArray(reinterpret_cast<const char*>(string.utf16()), string.size() * 2);
    };
    const auto makeNodes = [](std::initializer_list<std::array<quint64, 3>> nodes)
    {
        QByteArray list = QByteArray::fromHex("0200") + ToBytes(nodes.size(), 2) + ToBytes(0, 4);
        for(const std::array<quint64, 3>& node : nodes)
        {
            list += ToBytes(node[0], 8) + ToBytes(node[1], 8) + ToBytes(node[2], 8);
        }
        return list;
    };
    const std::vector<std::pair<quint64, QByteArray>> blocks{
        { 4, MakeOutlookValues({ { 0x30010000 | TEXT, wide("Inbox") } }) },
        { 8, MakeOutlookValues({ { 0x00370000 | TEXT, wide("\1\1Hi") }, { 0x10000000 | TEXT, wide("Text") }, { 0x0C1A0000 | TEXT, wide("A") } }) },
        { 12, MakeOutlookValues({ { 0x37010102, QByteArrayLiteral("data") }, { 0x37070000 | TEXT, wide("a.txt") } }) },
        { 16, MakeOutlookValues({ { 0x3701000D, ToBytes(0x24, 4) + ToBytes(4, 4) }, { 0x37070000 | TEXT, wide("b") } }) },
        { 22, makeNodes({ { 0x8025, 12, 0 }, { 0x8045, 16, 26 } }) },
        { 26, makeNodes({ { 0x24, 30, 0 } }) },
        { 30, QByteArray::fromHex("01010100 04000000") + ToBytes(8, 8) },
    };
    const auto makePage = [](QByteArray items, quint64 count, quint64 itemSize, const QByteArray& kind)
    {
        return (items.leftJustified(488, '\0') + ToBytes(count, 1) + ToBytes(count, 1) + ToBytes(itemSize, 1)).leftJustified(496, '\0') + kind + kind + QByteArray(14, '\0');
    };

    QByteArray data;
    QByteArray blockList;
    const qsizetype dataStart = HEAD_SIZE + 2 * PAGE_SIZE;
    for(const auto& [number, block] : blocks)
    {
        blockList += ToBytes(number, 8) + ToBytes(static_cast<quint64>(dataStart + data.size()), 8) + ToBytes(static_cast<quint64>(block.size()), 2) + ToBytes(2, 2) + ToBytes(0, 4);
        data += block;
        const quint32 sum = ~NCrc32::Update(~quint32{ 0 }, reinterpret_cast<const quint8*>(block.constData()), static_cast<size_t>(block.size()));
        data.append((ALIGNMENT - (block.size() + TAIL_SIZE) % ALIGNMENT) % ALIGNMENT, '\0');
        data += ToBytes(static_cast<quint64>(block.size()), 2) + ToBytes(0, 2) + ToBytes(sum, 4) + ToBytes(number, 8);
    }
    const auto node = [](quint64 id, quint64 block, quint64 inner, quint64 parent)
    {
        return ToBytes(id, 8) + ToBytes(block, 8) + ToBytes(inner, 8) + ToBytes(parent, 8);
    };
    const QByteArray nodeList = node(0x142, 4, 0, 0x122) + node(0x200024, 8, 22, 0x142);
    QByteArray head = QByteArrayLiteral("!BDN") + ToBytes(0, 4) + QByteArrayLiteral("SM") + ToBytes(0x17, 2);
    head = head.leftJustified(216, '\0') + ToBytes(1, 8) + ToBytes(HEAD_SIZE, 8) + ToBytes(2, 8) + ToBytes(HEAD_SIZE + PAGE_SIZE, 8);
    return head.leftJustified(HEAD_SIZE, '\0') + makePage(nodeList, 2, 32, QByteArrayLiteral("\x81")) + makePage(blockList, blocks.size(), 24, QByteArrayLiteral("\x80")) + data;
}

// Programs with files in them, and packed images
void MakeBundles(const QString& root)
{
    const auto big = [](quint32 number)
    {
        const quint32 swapped = qToBigEndian(number);
        return QByteArray(reinterpret_cast<const char*>(&swapped), sizeof(swapped));
    };
    // A list of modules as Python saves it: [("a", (0, 12, 11))]
    const QByteArray module = qCompress(QByteArrayLiteral("code")).mid(4);
    const QByteArray list = QByteArrayLiteral("[") + ToBytes(1, 4) + QByteArrayLiteral(")\2z\1a)\3i") + ToBytes(0, 4) + 'i' + ToBytes(12, 4) + 'i' + ToBytes(static_cast<quint64>(module.size()), 4);
    const QByteArray library = QByteArray("PYZ\0", 4) + QByteArray::fromHex("2b0e0d0a") + big(static_cast<quint32>(12 + module.size())) + module + list;
    const QByteArray text = QByteArrayLiteral("text");
    const auto item = [&big](quint32 offset, quint32 size, char kind, const char* name)
    {
        return big(18 + 6) + big(offset) + big(size) + big(size) + '\0' + kind + QByteArray(name).leftJustified(6, '\0');
    };
    const quint32 librarySize = static_cast<quint32>(library.size());
    const QByteArray items = item(0, librarySize, 'z', "P.pyz") + item(librarySize, 4, 's', "main") + item(librarySize, 4, 'x', "a.txt");
    const quint32 size = librarySize + 4 + static_cast<quint32>(items.size()) + 88;
    const QByteArray tail = QByteArray::fromHex("4d45490c0b0a0b0e") + big(size) + big(librarySize + 4) + big(static_cast<quint32>(items.size())) + big(314) + QByteArray("python").leftJustified(64, '\0');
    WriteBytes(root + QStringLiteral("/NPythonFormatFuzz"), QStringLiteral("made"), QByteArrayLiteral("#!/bin/sh\n") + library + text + items + tail);

    const QByteArray mark = QByteArray::fromHex("8b1202b96a612038727b930214d7a03213f5b9e6efae3318ee3b2dce24b36aae");
    const QByteArray start = QByteArrayLiteral("#!/bin/sh\n") + ToBytes(60, 8) + mark + QByteArray(6, '\0') + text;
    WriteBytes(root + QStringLiteral("/NDotnetFormatFuzz"), QStringLiteral("made"), start + ToBytes(6, 4) + ToBytes(0, 4) + ToBytes(1, 4) + QByteArrayLiteral("\2id") + QByteArray(40, '\0') + ToBytes(56, 8) + ToBytes(4, 8) + ToBytes(0, 8) + QByteArrayLiteral("\1\5a.dll"));

    // A setup program of WiX with one cabinet, in which the list of the names is stored
    const QByteArray names = QByteArrayLiteral("<B><Payload FilePath=\"a\" SourcePath=\"0\"/></B>");
    const quint64 namesSize = static_cast<quint64>(names.size());
    const QByteArray cabinet = QByteArrayLiteral("MSCF") + ToBytes(0, 4) + ToBytes(70 + namesSize, 4) + ToBytes(0, 4) + ToBytes(44, 4) + ToBytes(0, 4) + ToBytes(0x0103, 2) + ToBytes(1, 2) + ToBytes(1, 2) + ToBytes(0, 6) + ToBytes(62, 4) + ToBytes(1, 2) + ToBytes(0, 2) + ToBytes(namesSize, 4) + QByteArray(12, '\0') + QByteArray("0\0", 2) + ToBytes(0, 4) + ToBytes(namesSize, 2) + ToBytes(namesSize, 2) + names;
    const QByteArray program = QByteArrayLiteral("MZ").leftJustified(60, '\0') + ToBytes(64, 4) + QByteArray("PE\0\0", 4) + ToBytes(0x014C, 2) + ToBytes(1, 2) + QByteArray(12, '\0') + ToBytes(128, 2) + ToBytes(2, 2) + ToBytes(0x010B, 2).leftJustified(128, '\0') + QByteArray(".wixburn") + ToBytes(64, 4) + ToBytes(4096, 4) + ToBytes(64, 4) + ToBytes(256, 4) + QByteArray(16, '\0');
    const QByteArray bundle = ToBytes(0x00F14300, 4) + ToBytes(2, 4) + QByteArray(16, '\0') + ToBytes(320, 4) + QByteArray(12, '\0') + ToBytes(1, 4) + ToBytes(1, 4) + ToBytes(static_cast<quint64>(cabinet.size()), 4);
    WriteBytes(root + QStringLiteral("/NBurnFormatFuzz"), QStringLiteral("made"), program.leftJustified(256, '\0') + bundle.leftJustified(64, '\0') + cabinet);

    // A movie with pictures, sounds, data and names
    const auto tag = [](quint64 kind, const QByteArray& data)
    {
        return ToBytes(kind << 6 | 63, 2) + ToBytes(static_cast<quint64>(data.size()), 4) + data;
    };
    const QByteArray palette = ToBytes(1, 2) + ToBytes(3, 1) + ToBytes(2, 2) + ToBytes(2, 2) + ToBytes(1, 1) + qCompress(QByteArray(8 + 8, '\1')).mid(4);
    const QByteArray colors = ToBytes(2, 2) + ToBytes(5, 1) + ToBytes(2, 2) + ToBytes(1, 2) + qCompress(QByteArray(8, 'a')).mid(4);
    const QByteArray sound = ToBytes(3, 2) + ToBytes(0x1F, 1) + ToBytes(20, 4) + QByteArray(20, 'a');
    const QByteArray stream = tag(18, QByteArray::fromHex("061F0A00")) + tag(19, QByteArray(20, 'b'));
    const QByteArray movie = QByteArray(1, '\0') + ToBytes(0, 4) + tag(36, palette) + tag(20, colors) + tag(14, sound) + tag(8, QByteArray::fromHex("FFD8FFD9")) + tag(6, ToBytes(4, 2) + QByteArray::fromHex("FFD8FFD9")) + tag(39, ToBytes(5, 2) + ToBytes(1, 2) + stream + ToBytes(0, 2)) + tag(87, ToBytes(6, 2) + ToBytes(0, 4) + text) + tag(91, ToBytes(7, 2) + ToBytes(0, 4) + QByteArray("a\0OTTO", 6)) + tag(82, ToBytes(0, 4) + QByteArray("a\0code", 6)) + tag(76, ToBytes(1, 2) + ToBytes(1, 2) + QByteArray("Name\0", 5)) + ToBytes(0, 2);
    const QByteArray movieSize = ToBytes(static_cast<quint64>(movie.size()) + 8, 4);
    WriteBytes(root + QStringLiteral("/NFlashFormatFuzz"), QStringLiteral("made"), QByteArrayLiteral("FWS\x0A") + movieSize + movie);
    WriteBytes(root + QStringLiteral("/NFlashFormatFuzz"), QStringLiteral("packed"), QByteArrayLiteral("CWS\x0A") + movieSize + qCompress(movie).mid(4));

    // An update of Android with a stored piece and one of zeros
    const auto field = [](char number, const QByteArray& value)
    {
        return QByteArray(1, static_cast<char>(number << 3 | 2)) + static_cast<char>(value.size()) + value;
    };
    const QByteArray pieces = field(8, QByteArray::fromHex("0800 1000 1804") + field(6, QByteArray::fromHex("0800 1001"))) + field(8, QByteArray::fromHex("0806") + field(6, QByteArray::fromHex("0801 1001")));
    const QByteArray update = QByteArray::fromHex("188020") + field(13, field(1, QByteArrayLiteral("a")) + field(7, QByteArray::fromHex("088040")) + pieces);
    WriteBytes(root + QStringLiteral("/NUpdateFormatFuzz"), QStringLiteral("made"), QByteArrayLiteral("CrAU") + big(0) + big(2) + big(0) + big(static_cast<quint32>(update.size())) + big(0) + update + text);

    const QByteArray packed = qCompress(QByteArray(2048, 'a')).mid(4);
    QByteArray sizes = ToBytes(static_cast<quint64>(packed.size()) | 2ULL << 22, 3) + ToBytes(0, 3);
    for(qsizetype index = 0; index < sizes.size(); index++)
    {
        sizes[index] = static_cast<char>(sizes[index] ^ ~"IsZ!"[index % 4]);
    }
    WriteBytes(root + QStringLiteral("/NIszFormatFuzz"), QStringLiteral("made"), (QByteArrayLiteral("IsZ!") + ToBytes(64, 1) + ToBytes(1, 1) + ToBytes(1, 4) + ToBytes(2048, 2) + ToBytes(2, 4) + ToBytes(0, 1) + ToBytes(0, 8) + ToBytes(2, 4) + ToBytes(2048, 4) + ToBytes(3, 1) + ToBytes(0, 1) + ToBytes(64, 4) + ToBytes(0, 4) + ToBytes(70, 4)).leftJustified(64, '\0') + sizes + packed);
    WriteBytes(root + QStringLiteral("/NAesCryptFormatFuzz"), QStringLiteral("made"), QByteArray("AES\2\0\0\0", 7) + QByteArray(16 + 48 + 32 + 32, 'a') + '\4' + QByteArray(32, 'b'));
}

// Messages that GnuPG encrypted with the password "password"
void MakePgpMessages(const QString& root)
{
    const QString dir = root + QStringLiteral("/NPgpFormatFuzz");
    WriteBytes(dir, QStringLiteral("aes"), QByteArray::fromHex("8c0c0407010276382c6b0dd40498d24d016edfc6a029ebb1ee0675a7519925f7916d39c15f172cd812a79f20564fcc2772e0d2e0d43c7fbefbdc12d2835ae5c2f47f553d748bf972da6a4c4daeb565a90d54f07bc457d3fa50c4f46048"));
    WriteBytes(dir, QStringLiteral("cast5"), QByteArray::fromHex("8c0c04030102b15641b3dfa998fcd26f01bc97fdf6abb57f49e3eb68ef931aaf781b185a7a12133b93c5fb65cdd6f85513d884ba32627e099df6815887438b283016bb09f30d92a9ff01a6d29b0f20c61348ddd1a3ba5c07fbc9cb34f83164ec583fc02d2dc83244cf781c462dc033d7c06c98311fb23b4dd8412b354ab1cd"));
    WriteBytes(dir, QStringLiteral("des"), QByteArray::fromHex("8c0404020002c9286e20efd0e21829f9bbdc5e6f37ca849b830addf2070b1fd87113b91753c10329bc49e73ab79c3bfb"));
    WriteBytes(dir, QStringLiteral("ocb"), QByteArray::fromHex("8c4c05090201083879e0c03b551e074dc9e5dbb0e73279ea31d5bb1668d1f15e06f957fc0fb95468608fa6e05bb7dd12cfd72ce8b91de477585521d9ec3944bb837818012e8e42479a56e345b5c0d45b01090210da0bc192a5c65d22a7282c197658c64071e12dbb770f667ae9a09c9e8b14483ec301c7959a818baa64413cb397f427f5c0e8f721af0d0c8ffcdf3510157284237089cd2254bbf4721ccafa09e0a0c5528134551bb7f661"));
    WriteBytes(dir, QStringLiteral("packed"), QByteArray::fromHex("a3015ba396c45aac575251926dc1b03d233527275fa120bd4047019d0900"));
    WriteBytes(dir, QStringLiteral("armor"), QByteArrayLiteral("-----BEGIN PGP MESSAGE-----\n\nrCZiBXMudHh0azgAt2hlbGxvIHBncCwgaGVsbG8gcGdwLCBoZWxsbw==\n=D6v+\n-----END PGP MESSAGE-----\n"));
}

// Kindle books: a new one with two pages, a style, a font, and a list of chapters, and an old one with packed phrases
void MakeKindleBooks(const QString& root)
{
    const QString dir = root + QStringLiteral("/NMobiFormatFuzz");
    const auto makeDatabase = [](const QByteArray& kind, const QList<QByteArray>& records)
    {
        QByteArray file = QByteArray("book").leftJustified(60, '\0') + kind + QByteArray(8, '\0') + ToBigBytes(static_cast<quint64>(records.size()), 2);
        QByteArray data;
        for(const QByteArray& record : records)
        {
            file += ToBigBytes(static_cast<quint64>(78 + records.size() * 8 + data.size()), 4) + ToBigBytes(0, 4);
            data += record;
        }
        return file + data;
    };
    // The numbers at their places, up to the end of the header
    const auto makeHeader = [](const quint16 method, const quint32 textSize, const QList<std::pair<qsizetype, quint32>>& numbers)
    {
        QByteArray header = ToBigBytes(method, 2) + ToBigBytes(0, 2) + ToBigBytes(textSize, 4) + ToBigBytes(1, 2) + ToBigBytes(4096, 2) + ToBigBytes(0, 4) + "MOBI" + ToBigBytes(248, 4) + ToBigBytes(2, 4) + ToBigBytes(65001, 4);
        header = header.leftJustified(264, '\xFF');
        for(const auto& [pos, number] : numbers)
        {
            header.replace(pos, 4, ToBigBytes(number, 4));
        }
        return header + "EXTH" + ToBigBytes(21, 4) + ToBigBytes(1, 4) + ToBigBytes(100, 4) + ToBigBytes(9, 4) + 'a';
    };
    const auto makeTable = [](const QByteArray& tags, const QList<QByteArray>& entries, const int labels)
    {
        QByteArray head = ("INDX" + ToBigBytes(56, 4)).leftJustified(24, '\0') + ToBigBytes(1, 4);
        head = head.leftJustified(52, '\0') + ToBigBytes(static_cast<quint64>(labels), 4) + "TAGX" + ToBigBytes(static_cast<quint64>(12 + tags.size()), 4) + ToBigBytes(1, 4) + tags;
        QByteArray data;
        QByteArray places;
        for(const QByteArray& entry : entries)
        {
            places += ToBigBytes(static_cast<quint64>(56 + data.size()), 2);
            data += entry;
        }
        const QByteArray list = "INDX" + QByteArray(16, '\0') + ToBigBytes(static_cast<quint64>(56 + data.size()), 4) + ToBigBytes(static_cast<quint64>(entries.size()), 4);
        return QList<QByteArray>{ head, list.leftJustified(56, '\0') + data + "IDXT" + places };
    };
    const QByteArray end = QByteArray::fromHex("00000001");
    const QByteArray frame = QByteArrayLiteral("<html><body></body></html>");
    const QByteArray piece = QByteArrayLiteral("<p><a href=\"kindle:pos:fid:0000:off:0000000000\"><img src=\"kindle:embed:0001?mime=a\"/></a></p>");
    const QByteArray style = QByteArrayLiteral("a{b:url(kindle:flow:0001?mime=a)}");
    const auto pair = [](const qsizetype start, const qsizetype size)
    {
        return QByteArray(1, static_cast<char>(start)) + static_cast<char>(size | 0x80);
    };
    const QByteArray text = frame + piece + style;
    QList<QByteArray> records{ makeHeader(1, static_cast<quint32>(text.size()), { { 36, 8 }, { 108, 11 }, { 128, 0x40 }, { 192, 10 }, { 196, 2 }, { 240, 0 }, { 244, 6 }, { 248, 2 }, { 252, 4 } }), text };
    records += makeTable(QByteArray::fromHex("06020100") + end, { QByteArrayLiteral("\x02"
                                                                                    "12") +
                                                                  '\1' + QByteArray::fromHex("80") + ToBytes(static_cast<quint64>(piece.size()) | 0x80, 1) },
                         0);
    records += makeTable(QByteArray::fromHex("01010100 06020200") + end, { QByteArrayLiteral("\1a\3\x81\x80") + static_cast<char>(frame.size() | 0x80) }, 0);
    records += makeTable(QByteArray::fromHex("01010100 03010200 04010400 06021800") + end, { QByteArrayLiteral("\1a\x0F\x80\x80\x80") + pair(0, 1).replace(0, 1, QByteArray::fromHex("80")) }, 1);
    records += QByteArrayLiteral("\x81"
                                 "b") +
               QByteArray(8, '\0');
    records += QByteArrayLiteral("");
    records += "FDST" + ToBigBytes(12, 4) + ToBigBytes(2, 4) + ToBigBytes(0, 4) + ToBigBytes(static_cast<quint64>(text.size() - style.size()), 4) + ToBigBytes(static_cast<quint64>(text.size() - style.size()), 4) + ToBigBytes(static_cast<quint64>(text.size()), 4);
    records += "FONT" + ToBigBytes(4, 4) + ToBigBytes(3, 4) + ToBigBytes(26, 4) + ToBigBytes(2, 4) + ToBigBytes(24, 4) + QByteArray(2, '\0') + qCompress(QByteArrayLiteral("font")).mid(4);
    records.removeAt(9);
    records.insert(9, QByteArrayLiteral("RESC<a>"));
    WriteBytes(dir, QStringLiteral("new"), makeDatabase(QByteArrayLiteral("BOOKMOBI"), records));

    // All codes have 8 bits. The first phrase is packed again.
    QByteArray codes = "HUFF" + ToBigBytes(24, 4) + ToBigBytes(24, 4) + ToBigBytes(24 + 1024, 4) + QByteArray(8, '\0');
    for(int index = 0; index < 256; index++)
    {
        codes += ToBigBytes(0xFF88, 4);
    }
    codes += QByteArray(256, '\0');
    const QByteArray phrases = "CDIC" + ToBigBytes(16, 4) + ToBigBytes(2, 4) + ToBigBytes(1, 4) + ToBigBytes(4, 2) + ToBigBytes(8, 2) + ToBigBytes(2, 2) + QByteArray::fromHex("fefe") + ToBigBytes(0x8001, 2) + 'a';
    const QByteArray place = QByteArrayLiteral("<html><head></head><a filepos=0000000005>a</a><img recindex=\"00001\"></html>");
    WriteBytes(dir, QStringLiteral("phrases"), makeDatabase(QByteArrayLiteral("BOOKMOBI"), { makeHeader(0x4448, 3, { { 36, 6 }, { 112, 2 }, { 116, 2 }, { 240, 0 } }), QByteArray::fromHex("fffefe"), codes, phrases }));
    WriteBytes(dir, QStringLiteral("old"), makeDatabase(QByteArrayLiteral("BOOKMOBI"), { makeHeader(2, static_cast<quint32>(place.size()), { { 36, 6 }, { 108, 2 }, { 240, 3 } }), place + QByteArray::fromHex("0081"), QByteArrayLiteral("GIF89a") }));
    WriteBytes(dir, QStringLiteral("palm"), makeDatabase(QByteArrayLiteral("TEXtREAd"), { ToBigBytes(2, 2) + ToBigBytes(0, 2) + ToBigBytes(9, 4) + ToBigBytes(1, 2) + ToBigBytes(4096, 2) + ToBigBytes(0, 4), QByteArrayLiteral("\1\x80"
                                                                                                                                                                                                                                "abc\x80\x18\xE1") }));
    WriteBytes(dir, QStringLiteral("records"), makeDatabase(QByteArrayLiteral("DATAabcd"), { QByteArrayLiteral("a"), QByteArrayLiteral("b") }));
}

// Files as text, in all forms
void MakeTextFiles(const QString& root)
{
    const QString dir = root + QStringLiteral("/NUueFormatFuzz");
    WriteBytes(dir, QStringLiteral("uu"), QByteArrayLiteral("begin 644 a\n#86)C\n`\nend\n"));
    WriteBytes(dir, QStringLiteral("xx"), QByteArrayLiteral("begin 644 a\n1MKFXMKFXMKFXMKFXMKFXMKFXaaaa\n+\nend\n"));
    WriteBytes(dir, QStringLiteral("base64"), QByteArrayLiteral("begin-base64 644 a\nYWJj\n====\n"));
    WriteBytes(dir, QStringLiteral("yenc"), QByteArrayLiteral("=ybegin part=2 total=2 line=128 size=4 name=a\r\n=ypart begin=3 end=4\r\n=}a\r\n=yend size=2\r\n=ybegin part=1 line=128 size=4 name=a\r\n=ypart begin=1 end=2\r\nab\r\n=yend size=2 crc32=00000000\r\n"));
}

// StuffIt archives with the methods that our writer does not use, in both kinds of archives
void MakeStuffItArchives(const QString& root)
{
    const QString dir = root + QStringLiteral("/NStuffItFormatFuzz");
    QByteArray data;
    for(int index = 0; index < 200; index++)
    {
        data += static_cast<char>(index * index + 37);
    }
    for(const int method : { 1, 2, 3, 5, 13, 15 })
    {
        const QByteArray packed = (method == 13 ? QByteArrayLiteral("\x10") : method == 15 ? QByteArrayLiteral("As")
                                                                                           : QByteArray()) +
                                  data;
        const QByteArray parts = ToBigBytes(0, 4) + ToBigBytes(1000, 4) + ToBigBytes(0, 4) + ToBigBytes(static_cast<quint64>(packed.size()), 4) + QByteArray(12, '\0');
        const QByteArray old = QByteArrayLiteral("SIT!") + ToBigBytes(1, 2) + ToBigBytes(0, 4) + QByteArrayLiteral("rLau") + QByteArray(8, '\0') + ToBigBytes(0, 1) + ToBigBytes(static_cast<quint64>(method), 1) + QByteArrayLiteral("\1a") + QByteArray(80, '\0') + parts + packed;
        WriteBytes(dir, QStringLiteral("old%1").arg(method), old);
        constexpr int START = 114;
        constexpr int HEADER_SIZE = 49;
        const QByteArray entry = ToBigBytes(0xA5A5A5A5, 4) + ToBigBytes(1, 2) + ToBigBytes(HEADER_SIZE, 2) + QByteArray(22, '\0') + ToBigBytes(1, 2) + ToBigBytes(0, 2) + ToBigBytes(1000, 4) + ToBigBytes(static_cast<quint64>(packed.size()), 4) + ToBigBytes(0, 4) + ToBigBytes(static_cast<quint64>(method), 1) + ToBigBytes(0, 1) + 'a';
        const QByteArray start = QByteArrayLiteral("StuffIt (c)1997-").leftJustified(88, ' ') + ToBigBytes(START, 4);
        WriteBytes(dir, QStringLiteral("new%1").arg(method), start.leftJustified(START, '\0') + entry + QByteArray(36, '\0') + packed);
    }
}

// One track of an Amiga disk for each method. Noise is a good start for most of them.
void MakeMashedDisks(const QString& root)
{
    constexpr quint64 TRACK_SIZE = 11264;
    constexpr quint64 METHOD_COUNT = 7;
    QByteArray data;
    for(int index = 0; index < 400; index++)
    {
        data += static_cast<char>(index * index + 37);
    }
    for(quint64 method = 0; method < METHOD_COUNT; method++)
    {
        const QByteArray track = QByteArrayLiteral("TR") + ToBigBytes(0, 4) + ToBigBytes(static_cast<quint64>(data.size()), 2) + ToBigBytes(TRACK_SIZE, 2) + ToBigBytes(TRACK_SIZE, 2) + ToBigBytes(method == 0 ? 0 : 1, 1) + ToBigBytes(method, 1) + ToBigBytes(0, 4);
        WriteBytes(root + QStringLiteral("/NFloppyFormatFuzz"), QStringLiteral("method%1").arg(method), (QByteArrayLiteral("DMS!") + QByteArray(52, '\0') + track + data + track + data));
    }
}

// A font in each form, with an empty glyph, one with three points, and one that is made of another
void MakeWebFonts(const QString& root)
{
    const QString dir = root + QStringLiteral("/NWebFontFormatFuzz");
    const QByteArray header = QByteArray(34, '\0') + ToBigBytes(1, 2); // one glyph has a width of its own
    const QByteArray sizes = ToBigBytes(6, 4) + ToBigBytes(1, 4) + ToBigBytes(3, 4) + ToBigBytes(4, 4) + ToBigBytes(6, 4) + ToBigBytes(12, 4) + ToBigBytes(0, 4);
    const QByteArray glyphs = ToBigBytes(0, 4) + ToBigBytes(3, 2) + ToBigBytes(0, 2) + sizes + QByteArray::fromHex("0000 0001 FFFF 03 018A94 0A0B0C00 0000 0001 0000 20000000 0000000000100010");
    const QByteArray widths = QByteArray::fromHex("03 0100");
    const QByteArray list = QByteArray::fromHex("0A") + static_cast<char>(40) + static_cast<char>(glyphs.size()) + QByteArray::fromHex("0B 08 00 02 24 43 0C 03");
    const QByteArray tables = glyphs + header + widths;
    const std::vector<quint8> packed = NBrotliEncoder::Pack({ reinterpret_cast<const quint8*>(tables.constData()), static_cast<size_t>(tables.size()) }, NPackLevel::NORMAL);
    const QByteArray data(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()));
    const QByteArray fields = ToBigBytes(0, 4) + ToBigBytes(4, 2) + ToBigBytes(0, 2) + ToBigBytes(300, 4) + ToBigBytes(static_cast<quint64>(data.size()), 4) + ToBigBytes(0, 24);
    WriteBytes(dir, QStringLiteral("new"), QByteArrayLiteral("wOF2") + ToBigBytes(0x00010000, 4) + fields + list + data);
    WriteBytes(dir, QStringLiteral("collection"), QByteArrayLiteral("wOF2ttcf") + fields + list + ToBigBytes(0x00010000, 4) + QByteArray::fromHex("01 04 00010000 00010203") + data);
    const QByteArray zlib = qCompress(QByteArray(100, 'a')).sliced(sizeof(quint32));
    WriteBytes(dir, QStringLiteral("old"), QByteArrayLiteral("wOFF") + ToBigBytes(0x00010000, 4) + ToBigBytes(0, 4) + ToBigBytes(1, 2) + ToBigBytes(0, 2) + ToBigBytes(200, 4) + ToBigBytes(0, 4) + ToBigBytes(64, 4) + ToBigBytes(static_cast<quint64>(zlib.size()), 4) + ToBigBytes(100, 4) + ToBigBytes(64, 4) + ToBigBytes(4, 4) + QByteArrayLiteral("head") + ToBigBytes(64, 4) + ToBigBytes(static_cast<quint64>(zlib.size()), 4) + ToBigBytes(100, 4) + ToBigBytes(0, 4) + zlib);
}

// One archive for each writer that takes any files. They go to the fuzzer of all formats.
void MakeAnyArchives(const QString& root, const std::vector<quint8>& text)
{
    constexpr qsizetype MAX_PLAIN_SIZE = 64 * 1024; // Larger ones are images, or not useful as a start.
    const QByteArray content(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
    const NPackMonitor monitor([](quint64)
                               {
                                   return true;
                               });
    const NPackInput input(monitor);
    const QTemporaryDir temp;
    NArchiveHub hub;
    NFormatRegistry::Register(hub);
    const QStringList suffixes = hub.GetPackSuffixes();
    for(const QString& suffix : suffixes)
    {
        const NArchiveHub::NWriterChoice choice = hub.FindWriter(QLatin1Char('.') + suffix);
        for(const bool isSingle : { false, true })
        {
            NPackJob job;
            job.suffix = suffix;
            job.items = { NPackItem::Make(QStringLiteral("a.txt"), content) };
            if(!isSingle)
            {
                job.items.push_back(NPackItem::Make(QStringLiteral("b.bin"), QByteArrayLiteral("small")));
            }
            for(NPackItem& item : job.items)
            {
                item.slot = NPackSlot::MAIN;
            }
            const QList<NPackSlot> places = choice.writer->GetSlots(suffix);
            for(const NPackSlot& place : places)
            {
                if(!place.IsForFiles())
                {
                    job.values.insert(place.key, place.value);
                }
            }
            const QString path = temp.filePath(QStringLiteral("any"));
            try
            {
                NFileWriter out(path);
                choice.writer->Write(job, input, out);
                out.Commit();
            }
            catch(const NArchiveError&)
            {
                continue; // It wants other files.
            }
            const QByteArray bytes = ReadBytes(path);
            const QByteArray packed = bytes.size() <= MAX_PLAIN_SIZE ? '\0' + bytes : '\1' + NFuzzArchive::PackBlocks(bytes);
            WriteBytes(root + QStringLiteral("/NAnyFormatFuzz"), suffix, packed);
            break;
        }
    }
}

// Mails in all forms: as text, from Outlook, and its data file
void MakeMails(const QString& root)
{
    const QByteArray mail = QByteArrayLiteral("From: =?utf-8?B?6rCA?= <a@example.com>\r\nSubject: =?euc-kr?Q?=B0=A1?= a\r\nDate: Mon, 1 Jan 2024 00:00:00 +0900\r\nContent-Type: multipart/mixed;\r\n boundary=\"b\"\r\n\r\n--b\r\nContent-Type: text/plain; charset=iso-2022-jp\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\nA=42=\r\nC\r\n--b\r\nContent-Type: text/html\r\nContent-Transfer-Encoding: base64\r\n\r\nPGI+YTwvYj4=\r\n--b\r\nContent-Disposition: attachment; filename*0*=utf-8''a%20; filename*1=\"b.txt\"\r\n\r\ndata\r\n--b\r\nContent-Type: message/rfc822\r\n\r\nSubject: c\r\n\r\ntext\r\n--b--\r\n");
    const QString dir = root + QStringLiteral("/NMailFormatFuzz");
    WriteBytes(dir, QStringLiteral("eml"), mail);
    WriteBytes(dir, QStringLiteral("mbox"), QByteArrayLiteral("From a@example.com Mon Jan  1 00:00:00 2024\n") + QByteArray(mail).replace("\r\n", "\n") + QByteArrayLiteral("\nFrom b@example.com Mon Jan  1 00:00:00 2024\nSubject: d\n\n>From here\n"));
    WriteBytes(dir, QStringLiteral("emlx"), QByteArray::number(mail.size()) + '\n' + mail + QByteArrayLiteral("<?xml version=\"1.0\"?><plist/>"));

    const auto item = [](quint64 level, quint64 tag, const QByteArray& data)
    {
        return ToBytes(level, 1) + ToBytes(tag, 4) + ToBytes(static_cast<quint64>(data.size()), 4) + data + ToBytes(0, 2);
    };
    const QByteArray values = ToBytes(3, 4) + ToBytes(0x1000001E, 4) + ToBytes(1, 4) + ToBytes(5, 4) + QByteArray("Text\0\0\0\0", 8) + ToBytes(0x8000001E, 4) + QByteArray(16, 'x') + ToBytes(0, 4) + ToBytes(1, 4) + ToBytes(1, 4) + ToBytes(2, 4) + QByteArray("a\0\0\0", 4) + ToBytes(0x00390040, 4) + ToBytes(0, 8);
    const QByteArray rtf = QByteArrayLiteral("LZFu");
    const QByteArray packed = ToBytes(1, 4) + ToBytes(0x10090102, 4) + ToBytes(1, 4) + ToBytes(28, 4) + ToBytes(24, 4) + ToBytes(20, 4) + rtf + ToBytes(0, 4) + QByteArray::fromHex("0C 7B5C 0006 0010 6162 00 7D00");
    WriteBytes(root + QStringLiteral("/NTnefFormatFuzz"), QStringLiteral("made"), ToBytes(0x223E9F78, 4) + ToBytes(1, 2) + item(1, 0x00069007, ToBytes(949, 8)) + item(1, 0x00018004, QByteArrayLiteral("Hi")) + item(1, 0x00069003, values) + item(2, 0x00069002, QByteArray(14, '\0')) + item(2, 0x00018010, QByteArray("a.txt\0", 6)) + item(2, 0x0006800F, QByteArrayLiteral("data")) + item(2, 0x00069005, packed));
    WriteBytes(root + QStringLiteral("/NPstFormatFuzz"), QStringLiteral("made"), MakeOutlookFile());

    const auto wide = [](const char* text)
    {
        const QString string = QString::fromLatin1(text);
        return QByteArray(reinterpret_cast<const char*>(string.utf16()), string.size() * 2);
    };
    WriteBytes(root + QStringLiteral("/NCompoundFormatFuzz"), QStringLiteral("msg"), MakeCompound({ { QStringLiteral("__properties_version1.0"), QByteArray(32, '\0') + ToBytes(0x00390040, 4) + ToBytes(6, 4) + ToBytes(0x01DA3C00'00000000, 8) }, { QStringLiteral("__substg1.0_0037001F"), wide("Hi") }, { QStringLiteral("__substg1.0_1000001F"), wide("Text") }, { QStringLiteral("__substg1.0_10090102"), packed.mid(16) }, { QStringLiteral("__attach_version1.0_#00000000/__properties_version1.0"), QByteArray(8, '\0') }, { QStringLiteral("__attach_version1.0_#00000000/__substg1.0_3707001F"), wide("a.txt") }, { QStringLiteral("__attach_version1.0_#00000000/__substg1.0_37010102"), QByteArrayLiteral("data") } }));
}

QByteArray ToFloats(std::initializer_list<float> values)
{
    QByteArray bytes;
    for(const float value : values)
    {
        bytes += ToBytes(std::bit_cast<quint32>(value), 4);
    }
    return bytes;
}

// One triangle in each 3D format, with little more than what the readers look for
void MakeModels(const QString& root)
{
    const auto write = [&root](const char* format, const QByteArray& data)
    {
        WriteBytes(root + QLatin1Char('/') + QLatin1StringView(format), QStringLiteral("made"), data);
    };
    const QByteArray triangle = ToFloats({ 0, 0, 0, 1, 0, 0, 0, 1, 0 });
    const QByteArray corners = QByteArray::fromHex("0000 0100 0200");

    write("NStlFormatFuzz", QByteArray(80, ' ') + ToBytes(1, 4) + ToFloats({ 0, 0, 1 }) + triangle + QByteArray(2, '\0'));
    write("NPlyFormatFuzz", QByteArrayLiteral("ply\nformat ascii 1.0\ncomment TextureFile a.png\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\nproperty uchar green\nproperty uchar blue\nelement face 1\nproperty list uchar int vertex_indices\nelement tristrips 1\nproperty list int int vertex_indices\nend_header\n0 0 0 255 0 0\n1 0 0 0 255 0\n0 1 0 0 0 255\n3 0 1 2\n4 0 1 2 -1\n"));
    write("NMd5FormatFuzz", QByteArrayLiteral("MD5Version 10\nnumJoints 1\nnumMeshes 1\njoints {\n\"origin\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nshader \"a\"\nnumverts 3\nvert 0 ( 0 0 ) 0 1\nvert 1 ( 1 0 ) 1 1\nvert 2 ( 0 1 ) 2 1\nnumtris 1\ntri 0 0 1 2\nnumweights 3\nweight 0 0 1 ( 0 0 0 )\nweight 1 0 1 ( 1 0 0 )\nweight 2 0 1 ( 0 1 0 )\n}\n"));
    write("NDirectXFormatFuzz", QByteArrayLiteral("xof 0303txt 0032\nFrame F { FrameTransformMatrix { 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1;; } Mesh M { 3; 0;0;0;, 1;0;0;, 0;1;0;; 1; 3;0,1,2;; MeshMaterialList { 1; 1; 0;; Material { 1;1;1;1;; 0; 0;0;0;; 0;0;0;; TextureFilename { \"a.png\"; } } } MeshTextureCoords { 3; 0;0;, 1;0;, 0;1;; } } }\n"));
    write("NColladaFormatFuzz", QByteArrayLiteral("<COLLADA><library_geometries><geometry id=\"g\"><mesh><source id=\"p\"><float_array id=\"a\" count=\"9\">0 0 0 1 0 0 0 1 0</float_array><technique_common><accessor source=\"#a\" count=\"3\" stride=\"3\"/></technique_common></source><vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/></vertices><polylist count=\"1\" material=\"m\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><vcount>3</vcount><p>0 1 2</p></polylist></mesh></geometry></library_geometries><library_visual_scenes><visual_scene id=\"s\"><node><translate>1 2 3</translate><instance_geometry url=\"#g\"/></node></visual_scene></library_visual_scenes><scene><instance_visual_scene url=\"#s\"/></scene></COLLADA>"));
    write("NUsdFormatFuzz", QByteArrayLiteral("#usda 1.0\n( upAxis = \"Z\" )\ndef Xform \"A\"\n{\n    double3 xformOp:translate = (1, 2, 3)\n    uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    def Mesh \"M\"\n    {\n        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]\n        int[] faceVertexCounts = [3]\n        int[] faceVertexIndices = [0, 1, 2]\n    }\n}\n"));
    write("NGltfFormatFuzz", QByteArrayLiteral(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"translation":[1,2,3]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],"bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36,"uri":"data:;base64,)") + triangle.toBase64() + QByteArrayLiteral("\"}]}"));
    write("NFbxFormatFuzz", QByteArrayLiteral("; FBX 7.4.0 project file\nObjects:  {\n\tGeometry: 1, \"Geometry::\", \"Mesh\" {\n\t\tVertices: *9 {\n\t\t\ta: 0,0,0,1,0,0,0,1,0\n\t\t}\n\t\tPolygonVertexIndex: *3 {\n\t\t\ta: 0,1,-3\n\t\t}\n\t}\n\tModel: 2, \"Model::A\", \"Mesh\" {\n\t}\n}\nConnections:  {\n\tC: \"OO\",1,2\n\tC: \"OO\",2,0\n}\n"));
    write("NPrintModelFuzz", QByteArrayLiteral("<model unit=\"millimeter\"><resources><object id=\"1\"><mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"1\" z=\"0\"/></vertices><triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh></object><object id=\"2\"><components><component objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 5 0 0\"/></components></object></resources><build><item objectid=\"2\"/></build></model>"));

    // The old kind of model for MikuMikuDance: name, comment, points with a direction, a place in the texture and bones, then faces and a material
    QByteArray doll = QByteArrayLiteral("Pmd") + ToFloats({ 1 }) + QByteArray("A").leftJustified(20, '\0') + QByteArray("B").leftJustified(256, '\0') + ToBytes(3, 4);
    for(qsizetype point = 0; point < 3; point++)
    {
        doll += triangle.mid(point * 12, 12) + ToFloats({ 0, 0, 1, 0, 0 }) + QByteArray(6, '\0');
    }
    doll += ToBytes(3, 4) + corners + ToBytes(1, 4) + ToFloats({ 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 }) + QByteArray(2, '\0') + ToBytes(3, 4) + QByteArray("a.png").leftJustified(20, '\0');
    write("NMikuFormatFuzz", doll);

    // Chunks: number or name, size, content
    const auto wrap3ds = [](quint32 number, const QByteArray& data)
    {
        return ToBytes(number, 2) + ToBytes(static_cast<quint32>(data.size()) + 6, 4) + data;
    };
    const QByteArray mesh = wrap3ds(0x4100, wrap3ds(0x4110, ToBytes(3, 2) + triangle) + wrap3ds(0x4120, ToBytes(1, 2) + corners + QByteArray(2, '\0')));
    write("N3dStudioFormatFuzz", wrap3ds(0x4D4D, wrap3ds(0x3D3D, wrap3ds(0x4000, QByteArray("A", 2) + mesh))));
    const auto wrapIff = [](const char* name, const QByteArray& data)
    {
        return QByteArray(name) + ToBytes(qToBigEndian(static_cast<quint32>(data.size())), 4) + data;
    };
    const QByteArray place = QByteArray::fromHex("000000000000000000000000 3f8000000000000000000000 000000003f80000000000000");
    write("NLightwaveFormatFuzz", wrapIff("FORM", QByteArrayLiteral("LWO2") + wrapIff("TAGS", QByteArray("A", 2)) + wrapIff("PNTS", place) + wrapIff("POLS", QByteArrayLiteral("FACE") + QByteArray::fromHex("0003 0000 0001 0002"))));
    const auto wrapVox = [](const char* name, const QByteArray& data, const QByteArray& children = {})
    {
        return QByteArray(name) + ToBytes(static_cast<quint32>(data.size()), 4) + ToBytes(static_cast<quint32>(children.size()), 4) + data + children;
    };
    write("NVoxelFormatFuzz", QByteArrayLiteral("VOX ") + ToBytes(150, 4) + wrapVox("MAIN", {}, wrapVox("SIZE", ToBytes(2, 4) + ToBytes(2, 4) + ToBytes(2, 4)) + wrapVox("XYZI", ToBytes(1, 4) + QByteArray::fromHex("01010105"))));

    write("NMilkshapeFormatFuzz", QByteArrayLiteral("MS3D000000") + ToBytes(4, 4) + ToBytes(1, 2) + '\0' + ToFloats({ 0, 0, 0 }) + QByteArray(2, '\0') + QByteArray(6, '\0'));
    // For these, the fuzzer has to find the content by itself.
    write("NQuakeModelFormatFuzz", QByteArrayLiteral("IDP2") + ToBytes(8, 4) + QByteArray(60, '\0'));
    write("NHalfLifeModelFormatFuzz", QByteArrayLiteral("IDST") + ToBytes(10, 4) + QByteArray(236, '\0'));
    write("NRhinoFormatFuzz", QByteArrayLiteral("3D Geometry File Format        5") + QByteArray(64, '\0'));
    write("NBlendFormatFuzz", QByteArrayLiteral("BLENDER-v279DNA1") + ToBytes(32, 4) + QByteArray(16, '\0') + QByteArrayLiteral("SDNANAME") + ToBytes(0, 4) + QByteArrayLiteral("TYPE") + ToBytes(0, 4) + QByteArrayLiteral("TLENSTRC") + ToBytes(0, 4));
    write("NDracoFormatFuzz", QByteArrayLiteral("DRACO") + QByteArray::fromHex("0202 0100 0000 01 03 00") + corners + QByteArray(64, '\1'));
    write("NMeshoptFuzz", QByteArray::fromHex("010001 e1 00 fe 00") + QByteArray(15, '\0'));

    write("NOffFormatFuzz", QByteArrayLiteral("COFF\n3 1 0\n0 0 0 255 0 0\n1 0 0 0 255 0\n0 1 0 0 0 255\n3 0 1 2\n"));
    write("NAdditiveFormatFuzz", QByteArrayLiteral("<amf unit=\"inch\"><material id=\"2\"><color><r>1</r><g>0</g><b>0</b></color></material><object id=\"1\"><mesh><vertices><vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex><vertex><coordinates><x>1</x><y>0</y><z>0</z></coordinates></vertex><vertex><coordinates><x>0</x><y>1</y><z>0</z></coordinates></vertex></vertices><volume materialid=\"2\"><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume></mesh></object><constellation id=\"3\"><instance objectid=\"1\"><deltax>5</deltax><rz>90</rz></instance></constellation></amf>"));
    write("NX3dFormatFuzz", QByteArrayLiteral("#VRML V2.0 utf8\nDEF T Transform { translation 1 2 3 rotation 0 0 1 1.5 children [ Shape { appearance Appearance { material Material { diffuseColor 1 0 0 } texture ImageTexture { url [ \"a.png\" ] } } geometry IndexedFaceSet { coord Coordinate { point [ 0 0 0, 1 0 0, 0 1 0 ] } coordIndex [ 0, 1, 2, -1 ] } } Shape { geometry Extrusion { spine [ 0 0 0, 0 1 0, 1 2 0 ] } } Shape { geometry ElevationGrid { xDimension 2 zDimension 2 height [ 0 1 2 3 ] } } Shape { geometry Cone { } } ] }\nUSE T\n"));
    WriteBytes(root + QStringLiteral("/NX3dFormatFuzz"), QStringLiteral("xml"), QByteArrayLiteral("<X3D><Scene><Switch whichChoice='0'><Shape DEF='S'><IndexedTriangleStripSet index='0 1 2 -1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedTriangleStripSet></Shape></Switch><Shape USE='S'/></Scene></X3D>"));
    write("NAc3dFormatFuzz", QByteArrayLiteral("AC3Db\nMATERIAL \"m\" rgb 1 0 0 amb 0 0 0 emis 0 0 0 spec 0 0 0 shi 0 trans 0\nOBJECT world\nkids 1\nOBJECT poly\nname \"a\"\ndata 2\nhi\ntexture \"a.png\"\nloc 1 2 3\nnumvert 3\n0 0 0\n1 0 0\n0 1 0\nnumsurf 2\nSURF 0x0\nmat 0\nrefs 3\n0 0 0\n1 1 0\n2 0 1\nSURF 0x1\nmat 0\nrefs 3\n0 0 0\n1 1 0\n2 0 1\nkids 0\n"));
    write("NAseFormatFuzz", QByteArrayLiteral("*3DSMAX_ASCIIEXPORT 200\n*MATERIAL_LIST {\n*MATERIAL_COUNT 1\n*MATERIAL 0 {\n*MATERIAL_NAME \"m\"\n*SUBMATERIAL 0 {\n*MATERIAL_DIFFUSE 1 0 0\n*MAP_DIFFUSE {\n*BITMAP \"a.png\"\n}\n}\n}\n}\n*GEOMOBJECT {\n*NODE_NAME \"a\"\n*MESH {\n*MESH_VERTEX_LIST {\n*MESH_VERTEX 0 0 0 0\n*MESH_VERTEX 1 1 0 0\n*MESH_VERTEX 2 0 1 0\n}\n*MESH_FACE_LIST {\n*MESH_FACE 0: A: 0 B: 1 C: 2 AB: 1 *MESH_MTLID 0\n}\n*MESH_TVERTLIST {\n*MESH_TVERT 0 0 0 0\n}\n*MESH_TFACELIST {\n*MESH_TFACE 0 0 0 0\n}\n}\n*MATERIAL_REF 0\n}\n"));
    write("NValveTextFormatFuzz", QByteArrayLiteral("version 1\nnodes\n0 \"root\" -1\nend\nskeleton\ntime 0\n0 0 0 0 0 0 0\nend\ntriangles\na.bmp\n0 0 0 0 0 0 1 0 0\n0 1 0 0 0 0 1 1 0\n0 0 1 0 0 0 1 0 1 1 0 1\nend\n"));
    write("NDxfFormatFuzz", QByteArrayLiteral("0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n8\n0\n2\nB\n10\n1\n0\nLINE\n8\n0\n10\n0\n11\n1\n0\nARC\n10\n0\n40\n1\n50\n0\n51\n90\n0\nENDBLK\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\n3DFACE\n8\nL\n10\n0\n11\n1\n12\n0\n22\n1\n13\n0\n0\nINSERT\n2\nB\n10\n5\n70\n2\n44\n3\n0\nPOLYLINE\n70\n64\n0\nVERTEX\n10\n0\n70\n192\n0\nVERTEX\n10\n1\n70\n192\n0\nVERTEX\n20\n1\n70\n192\n0\nVERTEX\n70\n128\n71\n1\n72\n2\n73\n-3\n0\nSEQEND\n0\nENDSEC\n0\nEOF\n"));
    write("NOgreFormatFuzz", QByteArrayLiteral("<mesh><submeshes><submesh material=\"m\" usesharedvertices=\"false\" operationtype=\"triangle_list\"><faces count=\"1\"><face v1=\"0\" v2=\"1\" v3=\"2\"/></faces><geometry vertexcount=\"3\"><vertexbuffer positions=\"true\"><vertex><position x=\"0\" y=\"0\" z=\"0\"/></vertex><vertex><position x=\"1\" y=\"0\" z=\"0\"/></vertex><vertex><position x=\"0\" y=\"1\" z=\"0\"/></vertex></vertexbuffer></geometry></submesh></submeshes><submeshnames><submeshname name=\"a\" index=\"0\"/></submeshnames></mesh>"));
    write("NIrrlichtFormatFuzz", QByteArrayLiteral("<?xml version=\"1.0\"?><mesh xmlns=\"http://irrlicht.sourceforge.net/IRRMESH_09_2007\"><buffer><material><color name=\"Diffuse\" value=\"ffff0000\"/><texture name=\"Texture1\" value=\"a.png\"/></material><vertices type=\"standard\" vertexCount=\"3\">0 0 0 0 0 1 ffffffff 0 0\n1 0 0 0 0 1 ffffffff 1 0\n0 1 0 0 0 1 ffffffff 0 1</vertices><indices indexCount=\"3\">0 1 2</indices></buffer></mesh>"));
    write("NOpenGexFormatFuzz", QByteArrayLiteral("Metric (key = \"up\") {string {\"z\"}}\nGeometryNode $node1 { Name {string {\"a\"}} ObjectRef {ref {$geometry1}} MaterialRef (index = 0) {ref {$material1}} Transform { float[16] { {1,0,0,0, 0,1,0,0, 0,0,1,0, 1,2,3,1} } } Rotation (kind = \"z\") { float {1.5} } }\nGeometryObject $geometry1 { Mesh (primitive = \"triangles\") { VertexArray (attrib = \"position\") { float[3] { {0,0,0}, {1,0,0}, {0,1,0} } } IndexArray { unsigned_int32[3] { {0,1,2} } } } }\nMaterial $material1 { Name {string {\"m\"}} Color (attrib = \"diffuse\") { float[3] { {1,0,0} } } }\n"));

    // Chunks with one thing that holds a mesh
    const auto wrapBlitz = [](const char* name, const QByteArray& data)
    {
        return QByteArray(name) + ToBytes(static_cast<quint32>(data.size()), 4) + data;
    };
    const QByteArray wholeCorners = QByteArray::fromHex("00000000 01000000 02000000");
    const QByteArray blitzMesh = wrapBlitz("MESH", QByteArray(4, '\xFF') + wrapBlitz("VRTS", QByteArray(12, '\0') + triangle) + wrapBlitz("TRIS", QByteArray(4, '\0') + wholeCorners));
    write("NBlitzFormatFuzz", wrapBlitz("BB3D", ToBytes(1, 4) + wrapBlitz("NODE", QByteArray("A", 2) + ToFloats({ 0, 0, 0, 1, 1, 1, 1, 0, 0, 0 }) + blitzMesh)));

    // Header, one mesh, the list of points, a triangle, and the points
    constexpr quint32 HEADER_SIZE = 124;
    QByteArray quake = QByteArray("INTERQUAKEMODEL", 16) + ToBytes(2, 4) + QByteArray(8, '\0');
    for(const quint32 number : { 1U, HEADER_SIZE, 1U, HEADER_SIZE + 4, 1U, 3U, HEADER_SIZE + 28, 1U, HEADER_SIZE + 48 })
    {
        quake += ToBytes(number, 4);
    }
    quake = quake.leftJustified(HEADER_SIZE, '\0') + QByteArray(4, '\0');
    for(const quint32 number : { 0U, 0U, 0U, 3U, 0U, 1U, 0U, 0U, 7U, 3U, HEADER_SIZE + 60 })
    {
        quake += ToBytes(number, 4);
    }
    write("NIqmFormatFuzz", quake + wholeCorners + triangle);

    // A tree without objects: the versions, an empty object, and empty lists
    const auto toChild = [](quint32 place, bool isData)
    {
        return ToBytes(place, 4) + ToBytes(isData ? 0x80000000U : 0, 4);
    };
    write("NAlembicFormatFuzz", QByteArray::fromHex("4f67617761 ff 0001") + toChild(16, false) + toChild(6, false) + toChild(0, true) + toChild(0, true) + toChild(0, false) + toChild(0, true) + toChild(0, true) + toChild(0, true));
}

void MakeVideos(const QString& root, const std::vector<quint8>& noise)
{
    const auto write = [&root](const char* format, const char* name, const QByteArray& data)
    {
        WriteBytes(root + QLatin1Char('/') + QLatin1StringView(format), QLatin1StringView(name), data);
        WriteBytes(root + QStringLiteral("/NVideoLayoutFuzz"), QLatin1StringView(name), data);
    };
    const QByteArray random(reinterpret_cast<const char*>(noise.data()), static_cast<qsizetype>(noise.size()));
    // A single raw RGB pixel and a minimal IVF stream.
    const QByteArray stream = QByteArrayLiteral("vidsDIB ") + QByteArray(12, 0) + ToBytes(1, 4) + ToBytes(25, 4) + ToBytes(0, 4) + ToBytes(1, 4) + QByteArray(20, 0);
    const QByteArray bitmap = ToBytes(40, 4) + ToBytes(1, 4) + ToBytes(1, 4) + ToBytes(1, 2) + ToBytes(24, 2) + QByteArray(24, 0);
    const QByteArray track = QByteArrayLiteral("strlstrh") + ToBytes(56, 4) + stream + QByteArrayLiteral("strf") + ToBytes(40, 4) + bitmap;
    const QByteArray header = QByteArrayLiteral("hdrlLIST") + ToBytes(track.size(), 4) + track;
    const QByteArray movie = QByteArrayLiteral("AVI LIST") + ToBytes(header.size(), 4) + header + QByteArrayLiteral("LIST") + ToBytes(16, 4) + QByteArrayLiteral("movi00db") + ToBytes(4, 4) + random.first(4);
    write("NAviFormatFuzz", "rgb", QByteArrayLiteral("RIFF") + ToBytes(movie.size(), 4) + movie);
    write("NVideoFormatFuzz", "ivf", QByteArray::fromHex("444b49460000200056503830100010001900000001000000010000000000000004000000000000000000000001020304"));
    write("NVideoFormatFuzz", "avc", QByteArray::fromHex("000000016742001e0000000168aa0000016588"));
    write("NVideoFormatFuzz", "mkv", QByteArray::fromHex("1a45dfa38018538067ff1654ae6b88ae86d781018381011f43b67587a3858100008001"));
    write("NVideoFormatFuzz", "mkv-live", QByteArray::fromHex("1a45dfa38018538067ff1654ae6b88ae86d781018381011f43b675ffa38581000080011f43b675ffa3858100008001"));
    write("NVideoFormatFuzz", "hevc", QByteArray::fromHex("0000000140010c01000001420101010000012601ab"));
    write("NVideoFormatFuzz", "vvc", QByteArray::fromHex("0000000100790101000001000901"));
    write("NVideoFormatFuzz", "obu", QByteArray::fromHex("12000a0200013202abcd"));
    write("NVideoFormatFuzz", "mpeg", QByteArray::fromHex("000001b30a006013ffffe018000001000102030400000101ab"));
    write("NVideoFormatFuzz", "ps", QByteArray::fromHex("000001ba2100010001800001000001e0000401020304000001b9"));
    write("NVideoFormatFuzz", "ps-zeros", QByteArray::fromHex("000001ba210001000180000100000000000001e000040102030400000000"));
    write("NVideoFormatFuzz", "flv", QByteArray::fromHex("464c5601010000000900000000090000020000000000000017010000000d"));
    write("NVideoFormatFuzz", "ogg", QByteArrayLiteral("OggS\0\2") + QByteArray(20, 0) + QByteArrayLiteral("\1\7\x80theora"));
    const QByteArray packet = QByteArray::fromHex("47410010") + QByteArray(184, 0);
    write("NVideoFormatFuzz", "ts", packet.repeated(3));
    write("NVideoFormatFuzz", "m2ts", (QByteArray(4, 0) + packet).repeated(3));
    write("NVideoFormatFuzz", "mxf", QByteArray::fromHex("060e2b34020501010d0102010102040000060e2b34010201010d0103011501050003010203"));

    const auto box = [](const QByteArray& type, const QByteArray& body)
    {
        const QByteArray result = ToBigBytes(body.size() + 8, 4) + type + body;
        return result;
    };
    const QByteArray zero(4, 0);
    const QByteArray one = ToBigBytes(1, 4);
    const QByteArray tables = box("stsz", zero + zero + one + ToBigBytes(4, 4)) + box("stco", zero + one + ToBigBytes(20, 4)) + box("stsc", zero + one + one + one + one);
    const QByteArray media = box("hdlr", zero + zero + "vide") + box("minf", box("stbl", tables));
    const QByteArray video = box("trak", box("tkhd", zero + zero + zero + one) + box("mdia", media));
    write("NVideoFormatFuzz", "mp4", box("ftyp", "isom") + box("mdat", "data") + box("moov", video));

    const QByteArray layout = QByteArrayLiteral("NAZVIDEO1\2\2\15container.bin") + zero + QByteArrayLiteral("\11video.bin") + zero;
    const QByteArray parts = QByteArrayLiteral("\0") + ToBytes(4, 4) + zero + QByteArrayLiteral("\1") + ToBytes(8, 4) + zero;
    WriteBytes(root + QStringLiteral("/NVideoLayoutFuzz"), QStringLiteral("layout"), layout + parts);
}

void MakeSounds(const QString& root, const std::vector<quint8>& noise)
{
    const auto write = [&root](const char* format, const char* name, const QByteArray& data)
    {
        WriteBytes(root + QLatin1Char('/') + QLatin1StringView(format), QLatin1StringView(name), data);
    };
    const QByteArray random(reinterpret_cast<const char*>(noise.data()), static_cast<qsizetype>(noise.size()));
    const QByteArray id3 = QByteArrayLiteral("ID3\3") + QByteArray(5, '\0') + '\x30' + QByteArrayLiteral("TIT2") + ToBigBytes(4, 4) + QByteArray("\0\0\0abc", 6) + QByteArrayLiteral("APIC") + ToBigBytes(16, 4) + QByteArray("\0\0\0image/png\0\3\0ab", 18) + QByteArray(8, '\0');

    // 88 samples of two waves, packed by other programs
    const QByteArray flac = QByteArray::fromBase64("ZkxhQ4AAACIAIAAgAABlAAByCsRC8AAAAFj1IFYFGlXj/anGmJLTEvaW//hpiAAfS0YAAAosE/Ac6eYtx5woYUPb6A4ihFCCOAun0xPKmo/ddv8szjPsRIhz3NMo3apduNvkk0E4AAH/Kv81/3Z/sJ/XP+1n+JuYtS44CvOrc8bkdsAJ4foSAjyRxQ15aE+sskWXe5kgo8SIOFYh//hpiAEfXkYF+A/zGUwho+YtsZyOYKfcMA4kBEHkZxPNpNZULpp9vlKZ55iHEeIE5TBIVk/dnPdyyfyMAm0BR4CagEA8xZrTkQyy+tQBK/VZZVXrWiCzTRBRK0qqourro9sAoBf/+GmYAhf7Sv83/8vAAKANwAzQCKuYq/qDaa4+t6EovyAAhZhSWV2TJMq6ne3iTwgnBrWLKg8lkoYVMZcTmB0YR3MVOU/BR+GZ+I7PSpDBP5PAhlkUw0V16iuqU025/RLxMxGzvl/ISH73");
    write("NFlacFormatFuzz", "flac", id3 + flac);
    write("NCafFormatFuzz", "alac", QByteArray::fromBase64("Y2FmZgABAABkZXNjAAAAAAAAACBA5YiAAAAAAGFsYWMAAAAAAAAAAAAAEAAAAAACAAAAAGt1a2kAAAAAAAAAMAAAAAxmcm1hYWxhYwAAACRhbGFjAAAAAAAAEAAAECgKDgIAAAAAQAQAFYiAAACsRGRhdGEAAAAAAAAA0wAAAAAgABAAAACwPgINDAGL/hQBcf8UAH3/4AsMAMn+9ADd/2gAV//oD/hYB/4VBv+Exbwp8bWNcF4dAahmBAHIvlSOAHg3FgiwuCsABUHFEUEERlNXkcCjZNdEUMNRopJCscIQY0aWLri8aLn8nOyUKTHHCAtSMlOSnRX64i8dCu1npThNPzuR5nEB/wDVf8Avv/AJHrEVoIWkWY020XcLECHMAcygyQE0R5wRVfU552HRJkijWBxyzXxUgd2kyzUZKI4twyLaaJlElCqo5JxijLxwYWt0AAAAAAAAABoAAAAAAAAAAQAAAAAAAABYAAAAAAAAD6iBTw=="));
    write("NMp4FormatFuzz", "alac", QByteArray::fromBase64("AAAAHGZ0eXBNNEEgAAACAE00QSBpc29taXNvMgAAAAhmcmVlAAAA121kYXQgABAAAACwPgINDAGL/hQBcf8UAH3/4AsMAMn+9ADd/2gAV//oD/hYB/4VBv+Exbwp8bWNcF4dAahmBAHIvlSOAHg3FgiwuCsABUHFEUEERlNXkcCjZNdEUMNRopJCscIQY0aWLri8aLn8nOyUKTHHCAtSMlOSnRX64i8dCu1npThNPzuR5nEB/wDVf8Avv/AJHrEVoIWkWY020XcLECHMAcygyQE0R5wRVfU552HRJkijWBxyzXxUgd2kyzUZKI4twyLaaJlElCqo5JxijLwAAAKGbW9vdgAAAGxtdmhkAAAAAAAAAAAAAAAAAAAD6AAAAAIAAQAAAQAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAgAAAdV0cmFrAAAAXHRraGQAAAADAAAAAAAAAAAAAAABAAAAAAAAAAIAAAAAAAAAAAAAAAEBAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAkZWR0cwAAABxlbHN0AAAAAAAAAAEAAAACAAAAAAABAAAAAAFNbWRpYQAAACBtZGhkAAAAAAAAAAAAAAAAAACsRAAAAFhVxAAAAAAALWhkbHIAAAAAAAAAAHNvdW4AAAAAAAAAAAAAAABTb3VuZEhhbmRsZXIAAAAA+G1pbmYAAAAQc21oZAAAAAAAAAAAAAAAJGRpbmYAAAAcZHJlZgAAAAAAAAABAAAADHVybCAAAAABAAAAvHN0YmwAAABYc3RzZAAAAAAAAAABAAAASGFsYWMAAAAAAAAAAQAAAAAAAAAAAAIAEAAAAACsRAAAAAAAJGFsYWMAAAAAAAAQAAAQKAoOAgAAAABABAAViIAAAKxEAAAAGHN0dHMAAAAAAAAAAQAAAAEAAABYAAAAHHN0c2MAAAAAAAAAAQAAAAEAAAABAAAAAQAAABRzdHN6AAAAAAAAAM8AAAABAAAAFHN0Y28AAAAAAAAAAQAAACwAAAA9dWR0YQAAADVtZXRhAAAAAAAAACFoZGxyAAAAAAAAAABtZGlyYXBwbAAAAAAAAAAAAAAAAAhpbHN0"));
    write("NTtaFormatFuzz", "tta", QByteArray::fromBase64("VFRBMQEAAgAQAESsAABYAAAAZl43QfcAAAAC8fU6AACA1V/LBn+R6Pl2l+wNpsi1Ssma5szo6bQ2eBkCc2IAnP6MTmXkjjlsjnkXziOXjrcCONKKcuKUZ4KXZ5SVJJbtZ4ZHXnWBRbwkhLMRRsLFs9JwidkAGVl0GdjCWPc6nd2uZh3rXHnqF0Ixyq4lVl6PGtbgIn5ByBeHYoB9chmZ0mTIcZAlOyWTnZsxzDzQU4Y+lWHCyBKsK8HAynClSVOp0/NKlOKqaqGEkjNrXqQ65+/5iCo8e81O0WsT9ENYgw6jkqAKZSENskwrxPKy2e0+i9UPTdkDW+ns+w5Ek4mHN50SzIZ0aRs2mRLjOiayIskERnX3rA=="));
    write("NWavpackFormatFuzz", "whole", QByteArray::fromBase64("d3Zwa1wBAAAQBAAAWAAAAAAAAABYAAAAMRi8BKU1gSICAVdWAwITFRYWBAS+B1IImPQC9AUGngsUDdQLBAyiD3ARio8AAC0zQWiPbJT7Rs9NX053o98LOO7vGYTuUT/R/o5DNIfrqD4xp+yL6jJzmUvKDtSkT/DvHFW02OtCpKo3bYfhru11xtQPtIbwZnE777Mm/gRtdo/XJ/eUfNnPpddyEqp9Wq7jDnloh6V2UZsNSn+wdOmH2qR76tIj14eeD9crGCDvkD4+adr+QU+bVxdNF+40NvEm5rqYGKEp184DY7s7oUCVfkYwx50XzqP/tZ2w/GqOjSNYO2b3hEhpJb+JkftKt+HTXjb77sGsMXd6iy5TEo6at2+qthrhdIxmw66Uodm16+bx5PPxIIlsvwyUn3VG9iy34EZnu8rBYpfVMYfYCo3d0MPxV1eE+uKXJ7HfG308CV9zUrfFE+KhBV9qA70="));
    write("NWavpackFormatFuzz", "float", QByteArray::fromBase64("d3Zwa6ICAAAQBAAAWAAAAAAAAABYAAAAsxjgBI6NeLUCAVdWAwITFRYWBAS/EVUSmOoC6gUGBAzKD8sWBAzKD2cXCAIEAH1/iiIBAF8nitd0qQOE//+/fbXAt9by/383tVm+ZLz+/3ur0Jjv19X//16riu37nPD/v1dh5PooPfn/7+3O69w4zP7/eyGXLJcQp///7hEBOENN/v/bzCVxS4P5/3tcUedsdf8nGvR9uZj4L4ou+8rP8SfhSn2ZZ/jgzonLL7zL2V+ufmaOlq4950v7JArKMxTLt9FqX6MhP6sa7gFG+lsY7R4u8H5n/fvvx6Af35v8Y0Ln99+2PhX//WANvNeVvJ/ygvJqjf5Kbm/P08CXikif3v/uw96vTDIHu4l6Wlq7yf/vB0yKc/pDfhnPOOtVx4ehg6tWL53S251HSt4tUNxXCKK4bTz5eNse55mJ7wvmcT+C/JxFEYfY5LOI7Llv3//2DwKfFS9v/K/tA+/jkYrLHXLwXlTPy3n6/eWipp03qU/dUeSm03lFH5XIQ+5vDXhvJTmkuevNleUEhNpfVQlHVbP7QZrgax5dnsPufG2mzZuEnO/4OXlphLpd5N97csfXrGHslbE7vMZPxdtD4sA/0GmfiVP9uSf+cHdhv90BTxtY/R6nfw0o3AvV/YW0Ho8v67cEajiGT4+wQZMMzkcBv2pzjaOI+WXPnq+EXHURLfn+QiAn1bov1YNxqer5JJcFx+q9C1nPubiujrpX7xIpOGnOnOBvcjizNrnGcBg6Mj1f/KKdRtFn/+JaIhdMblgI5xxxPxDa4Mnrfrb7yoO983ICqsHq/sLhu+W99Bu6V0st9Ad8ioxmEN8b7bFcpJ3J0H9y7Xuw5kCMCwAA7XVXlraxxIrZIdD8IV5aiw49HbvQAA=="));

    // The same FLAC frames in the pages of an Ogg file: one packet for the start, one for texts, and the sound
    constexpr qsizetype FLAC_HEAD_SIZE = 42;
    const auto makePage = [](quint8 flags, quint32 end, const QByteArray& data)
    {
        const qsizetype whole = data.size() / 255;
        return QByteArray("OggS\0", 5) + static_cast<char>(flags) + ToBytes(end, 4) + QByteArray(4, '\0') + ToBytes(1, 4) + QByteArray(8, '\0') + static_cast<char>(whole + 1) + QByteArray(whole, '\xFF') + static_cast<char>(data.size() % 255) + data;
    };
    QByteArray start = QByteArray("\x7F"
                                  "FLAC\1\0\0\1",
                                  9) +
                       flac.first(FLAC_HEAD_SIZE);
    start[13] = '\0';
    const QByteArray texts = ToBytes(0, 4) + ToBytes(1, 4) + ToBytes(7, 4) + QByteArrayLiteral("TITLE=a");
    const QByteArray oggFlac = makePage(2, 0, start) + makePage(0, 0, QByteArrayLiteral("\x84") + ToBigBytes(static_cast<quint64>(texts.size()), 3) + texts) + makePage(4, 88, flac.sliced(FLAC_HEAD_SIZE));
    write("NOggFormatFuzz", "flac", oggFlac + oggFlac);
    write("NOggFormatFuzz", "vorbis", makePage(2, 0, QByteArrayLiteral("\1vorbis") + QByteArray(23, '\1')) + makePage(0, 0, QByteArrayLiteral("\3vorbis") + texts + '\1'));

    // Monkey's Audio, new and old. Any bytes are sound to it.
    const QByteArray frame = random.repeated(8);
    write("NMonkeyFormatFuzz", "new", QByteArrayLiteral("MAC ") + ToBytes(3990, 2) + ToBytes(0, 2) + ToBytes(52, 4) + ToBytes(24, 4) + ToBytes(4, 4) + ToBytes(0, 4) + ToBytes(static_cast<quint32>(frame.size()), 4) + QByteArray(24, '\0') + ToBytes(2000, 2) + ToBytes(0, 2) + ToBytes(73728, 4) + ToBytes(100, 4) + ToBytes(1, 4) + ToBytes(16, 2) + ToBytes(2, 2) + ToBytes(44100, 4) + ToBytes(80, 4) + frame);
    write("NMonkeyFormatFuzz", "old", QByteArrayLiteral("MAC ") + ToBytes(3900, 2) + ToBytes(2000, 2) + ToBytes(0x20, 2) + ToBytes(2, 2) + ToBytes(44100, 4) + ToBytes(0, 4) + ToBytes(0, 4) + ToBytes(1, 4) + ToBytes(100, 4) + ToBytes(36, 4) + frame);

    const QByteArray wavFormat = QByteArrayLiteral("fmt ") + ToBytes(16, 4) + ToBytes(1, 2) + ToBytes(2, 2) + ToBytes(44100, 4) + ToBytes(176400, 4) + ToBytes(4, 2) + ToBytes(16, 2);
    const QByteArray wav = QByteArrayLiteral("RIFF") + ToBytes(136, 4) + QByteArrayLiteral("WAVE") + wavFormat + QByteArrayLiteral("data") + ToBytes(100, 4) + random.first(100);
    write("NWaveFormatFuzz", "wav", wav + QByteArrayLiteral("LIST") + ToBytes(16, 4) + QByteArrayLiteral("INFOINAM") + ToBytes(4, 4) + QByteArray("abc", 4));
    write("NWaveFormatFuzz", "aiff", QByteArrayLiteral("FORM") + ToBigBytes(200, 4) + QByteArrayLiteral("AIFCCOMM") + ToBigBytes(22, 4) + ToBigBytes(2, 2) + ToBigBytes(25, 4) + ToBigBytes(16, 2) + QByteArray::fromHex("400eac44000000000000") + QByteArrayLiteral("NONESSND") + ToBigBytes(108, 4) + QByteArray(8, '\0') + random.first(100));
    write("NWaveFormatFuzz", "au", QByteArrayLiteral(".snd") + ToBigBytes(28, 4) + ToBigBytes(100, 4) + ToBigBytes(1, 4) + ToBigBytes(8000, 4) + ToBigBytes(1, 4) + QByteArray("abc", 4) + random.first(100));
    const QByteArray longEnd = QByteArray::fromHex("f3acd3118cd100c04f8edb8a");
    write("NWaveFormatFuzz", "w64", QByteArray::fromHex("726966662e91cf11a5d628db04c10000") + ToBytes(204, 4) + ToBytes(0, 4) + QByteArrayLiteral("wavefmt ").first(4) + longEnd + QByteArrayLiteral("fmt ") + longEnd + ToBytes(40, 4) + ToBytes(0, 4) + wavFormat.sliced(8) + QByteArrayLiteral("data") + longEnd + ToBytes(124, 4) + ToBytes(0, 4) + random.first(100));

    // Shorten: the head of a WAV file and a block of each kind, as bits
    QString bits;
    const auto addNumber = [&bits](quint32 number, unsigned size)
    {
        bits += QString(static_cast<qsizetype>(number >> size), QLatin1Char('0')) + QLatin1Char('1');
        for(unsigned bit = size; bit > 0; bit--)
        {
            bits += QLatin1Char((number >> (bit - 1) & 1) != 0 ? '1' : '0');
        }
    };
    const auto addLong = [&addNumber](quint32 number)
    {
        const unsigned size = static_cast<unsigned>(std::bit_width(number));
        addNumber(size, 2);
        addNumber(number, size);
    };
    for(const quint32 number : { 5U, 2U, 8U, 2U, 4U, 0U }) // 16 bits, two channels, 8 samples, two factors, four means
    {
        addLong(number);
    }
    constexpr qsizetype WAV_HEAD_SIZE = 44;
    constexpr quint32 VERBATIM = 9;
    addNumber(VERBATIM, 2);
    addNumber(static_cast<quint32>(WAV_HEAD_SIZE), 5);
    for(const char byte : wav.first(WAV_HEAD_SIZE))
    {
        addNumber(static_cast<quint8>(byte), 8);
    }
    constexpr quint32 PREDICTED = 7;
    for(const quint32 kind : { 0U, 1U, 2U, 3U, PREDICTED, PREDICTED, 0U, 0U })
    {
        addNumber(kind, 2);
        addNumber(4, 3);
        if(kind == PREDICTED)
        {
            addNumber(2, 2); // factors
            addNumber(12, 6);
            addNumber(5, 6);
        }
        for(quint32 index = 0; index < 8; index++)
        {
            addNumber(index * 5, 5);
        }
    }
    addNumber(4, 2); // the end
    QByteArray shorten = QByteArrayLiteral("ajkg\2");
    for(qsizetype pos = 0; pos < bits.size(); pos += 8)
    {
        shorten += static_cast<char>(bits.mid(pos, 8).leftJustified(8, QLatin1Char('0')).toUInt(nullptr, 2));
    }
    write("NShortenFormatFuzz", "wav", shorten + QByteArray(8, '\0'));

    // The sound of an SACD, packed and not
    const auto wrap = [](const char* name, const QByteArray& data)
    {
        return QByteArray(name) + ToBigBytes(static_cast<quint64>(data.size()), 8) + data + QByteArray(data.size() % 2, '\0');
    };
    // A low rate makes the frames short.
    const QByteArray settings = wrap("PROP", QByteArrayLiteral("SND ") + wrap("FS  ", ToBigBytes(60000, 4)) + wrap("CHNL", ToBigBytes(2, 2) + QByteArrayLiteral("SLFTSRGT")));
    // One filter and one table for both channels, each with two numbers
    const QByteArray dst = QByteArray::fromHex("fc020800414040") + random;
    const QByteArray mark = wrap("MARK", QByteArray(18, '\0') + ToBigBytes(1, 4) + 'a');
    write("NDsdFormatFuzz", "dst", QByteArrayLiteral("FRM8") + ToBigBytes(1000, 8) + QByteArrayLiteral("DSD ") + settings + wrap("DST ", wrap("FRTE", ToBigBytes(1, 4) + ToBigBytes(75, 2)) + wrap("DSTF", dst)));
    write("NDsdFormatFuzz", "dff", QByteArrayLiteral("FRM8") + ToBigBytes(1000, 8) + QByteArrayLiteral("DSD ") + settings + wrap("DSD ", random.first(100)) + wrap("DIIN", mark + mark) + wrap("ID3 ", id3));
    write("NDsdFormatFuzz", "dsf", QByteArrayLiteral("DSD ") + ToBytes(28, 4) + ToBytes(0, 4) + ToBytes(156, 4) + ToBytes(0, 4) + ToBytes(156, 4) + ToBytes(0, 4) + QByteArrayLiteral("fmt ") + ToBytes(52, 4) + ToBytes(0, 4) + ToBytes(1, 4) + ToBytes(0, 4) + ToBytes(2, 4) + ToBytes(2, 4) + ToBytes(2822400, 4) + ToBytes(1, 4) + ToBytes(256, 4) + ToBytes(0, 4) + ToBytes(32, 4) + ToBytes(0, 4) + QByteArrayLiteral("data") + ToBytes(76, 4) + ToBytes(0, 4) + random.first(64) + id3);

    write("NLossyFormatFuzz", "mp3", id3 + QByteArrayLiteral("\xFF\xFB") + QByteArrayLiteral("TAG") + QByteArray(125, 'a'));
    write("NLossyFormatFuzz", "ape-tag", QByteArrayLiteral("MPCK") + ToBytes(1, 4) + ToBytes(0, 4) + QByteArray("TITLE\0a", 7) + QByteArrayLiteral("APETAGEX") + ToBytes(2000, 4) + ToBytes(47, 4) + ToBytes(1, 4) + QByteArray(12, '\0'));
    const auto wrapAsf = [](const char* name, const QByteArray& data)
    {
        return QByteArray::fromHex(name) + ToBytes(static_cast<quint32>(data.size()) + 24, 4) + ToBytes(0, 4) + data;
    };
    const QByteArray picture = QByteArray("\3\2\0\0\0\0\0\0\0ab", 11);
    const QByteArray asfTexts = wrapAsf("3326b2758e66cf11a6d900aa0062ce6c", ToBytes(4, 2) + QByteArray(8, '\0') + QByteArray("a\0\0\0", 4)) + wrapAsf("40a4d0d207e3d21197f000a0c95ea850", ToBytes(1, 2) + ToBytes(20, 2) + QByteArray("W\0M\0/\0P\0i\0c\0t\0u\0r\0e\0", 20) + ToBytes(1, 2) + ToBytes(11, 2) + picture);
    write("NLossyFormatFuzz", "wma", wrapAsf("3026b2758e66cf11a6d900aa0062ce6c", ToBytes(2, 4) + QByteArray("\1\2", 2) + asfTexts));
}

// A short sound with tones, noise and a sudden start, packed in each way that the writers offer
void MakePackedSounds(const QString& root, const std::vector<quint8>& noise)
{
    constexpr quint32 RATE = 44100;
    constexpr size_t COUNT = 4000;
    constexpr size_t START = 1500;
    std::vector<float> samples; // left, right, left, ...
    QByteArray data;
    for(size_t index = 0; index < COUNT; index++)
    {
        const double place = static_cast<double>(index);
        const double tone = std::sin(place * 0.05) + std::sin(place * 0.31) / 2;
        const double rest = index < START ? 0 : noise[index % noise.size()] / 255.0 - 0.5;
        for(const double value : { 0.3 * tone + 0.2 * rest, 0.3 * tone - 0.1 * rest })
        {
            samples.push_back(static_cast<float>(value));
            data += ToBytes(static_cast<quint32>(static_cast<int>(value * 32767)), 2);
        }
    }
    const QTemporaryDir temp;
    WriteBytes(temp.path(), QStringLiteral("a.wav"), QByteArrayLiteral("RIFF") + ToBytes(static_cast<quint32>(data.size()) + 36, 4) + QByteArrayLiteral("WAVEfmt ") + ToBytes(16, 4) + ToBytes(1, 2) + ToBytes(2, 2) + ToBytes(RATE, 4) + ToBytes(4 * RATE, 4) + ToBytes(4, 2) + ToBytes(16, 2) + QByteArrayLiteral("data") + ToBytes(static_cast<quint32>(data.size()), 4) + data);
    NPackItem item;
    item.source = temp.filePath(QStringLiteral("a.wav"));
    item.path = QStringLiteral("a.wav");
    item.slot = QStringLiteral("sound");
    item.size = QFileInfo(item.source).size();
    const NPackMonitor monitor([](quint64)
                               {
                                   return true;
                               });
    const NPackInput input(monitor);
    const auto write = [&](const NArchiveWriter& writer, const QString& fuzzer, const QString& method = QString())
    {
        const QStringList suffixes = writer.GetSuffixes();
        for(const QString& suffix : suffixes)
        {
            for(const NPackLevel level : LEVELS)
            {
                NPackJob job;
                job.items = { item };
                job.suffix = suffix;
                job.level = level;
                job.values.insert(QStringLiteral("method"), method);
                const QString dir = root + QLatin1Char('/') + fuzzer;
                QDir().mkpath(dir);
                NFileWriter out(dir + QStringLiteral("/made-%1%2-%3").arg(suffix, method).arg(static_cast<int>(level)));
                writer.Write(job, input, out);
                out.Commit();
            }
        }
    };
    write(NAacWriter(), QStringLiteral("NAacFormatFuzz"));
    write(NFlacWriter(), QStringLiteral("NFlacFormatFuzz"));
    write(NMonkeyWriter(), QStringLiteral("NMonkeyFormatFuzz"));
    write(NMp4Writer(), QStringLiteral("NMp4FormatFuzz"));
    write(NMp4Writer(), QStringLiteral("NMp4FormatFuzz"), QStringLiteral("AAC"));
    write(NMpegWriter(), QStringLiteral("NMpegFormatFuzz"));
    write(NOggWriter(), QStringLiteral("NOggFormatFuzz"));
    write(NShortenWriter(), QStringLiteral("NShortenFormatFuzz"));
    write(NTtaWriter(), QStringLiteral("NTtaFormatFuzz"));
    write(NWavpackWriter(), QStringLiteral("NWavpackFormatFuzz"));
    item.slot = NPackSlot::MAIN;
    write(NAdxWriter(), QStringLiteral("NAdxFormatFuzz"));
    write(NCriWriter(), QStringLiteral("NCriFormatFuzz"));
    write(NFmodWriter(), QStringLiteral("NFmodFormatFuzz"));
    write(NWwiseWriter(), QStringLiteral("NWwiseBankFormatFuzz"));
    write(NWwiseWriter(), QStringLiteral("NWwiseFormatFuzz"));

    // Packets with their sizes in front. Speech has no encoder, but any bytes mean something to it.
    constexpr quint32 BITRATE = 64;
    constexpr size_t FRAME_COUNT = 3;
    std::vector<quint8> packets{ 1 };
    const auto add = [&packets](std::span<const quint8> packet)
    {
        packets.push_back(static_cast<quint8>(packet.size()));
        packets.insert(packets.end(), packet.begin(), packet.end());
    };
    const NOpusPacker packer({ 0, 1 }, NOpusPacker::RATE, BITRATE);
    for(const std::vector<quint8>& packet : packer.Pack(samples, FRAME_COUNT))
    {
        add(std::span(packet).first(std::min<size_t>(packet.size(), 255)));
    }
    for(const quint8 kind : { 0x08, 0x2C, 0x4B, 0x68, 0x7C, 0x98, 0xD0 })
    {
        constexpr size_t SIZE = 60;
        std::vector<quint8> packet(noise.begin(), noise.begin() + SIZE);
        packet.front() = kind;
        add(packet);
    }
    Write(root + QStringLiteral("/NOpusFuzz"), QStringLiteral("packets"), packets);
}

// Images of CDs. The fuzzers have only one file, so a list is its own image too.
void MakeDiscs(const QString& root, const std::vector<quint8>& noise)
{
    constexpr qsizetype SOUND_SECTOR_SIZE = 2352;
    const auto write = [&root](const char* format, const char* name, const QByteArray& data)
    {
        WriteBytes(root + QLatin1Char('/') + QLatin1StringView(format), QLatin1StringView(name), data);
    };
    const QByteArray sectors(2 * SOUND_SECTOR_SIZE, 'a');
    write("NCdFormatFuzz", "cue", QByteArrayLiteral("TITLE \"a\"\nFILE \"a.bin\" BINARY\n  TRACK 01 AUDIO\n    TITLE \"b\"\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    PREGAP 00:02:00\n    INDEX 00 00:00:01\n    INDEX 01 00:00:01\n") + QByteArray(2 * SOUND_SECTOR_SIZE, ' '));
    write("NCdFormatFuzz", "gdi", QByteArrayLiteral("2\n1 0 4 2352 a.bin 0\n2 600 0 2352 \"b.raw\" 0\n") + QByteArray(2 * SOUND_SECTOR_SIZE, ' '));
    write("NCdrdaoFormatFuzz", "toc", QByteArrayLiteral("CD_DA\nCD_TEXT { LANGUAGE_MAP { 0 : EN } LANGUAGE 0 { TITLE \"a\" } }\nTRACK AUDIO\nCD_TEXT { LANGUAGE 0 { TITLE \"b\" } }\nSILENCE 00:00:01\nFILE \"a.bin\" 0 00:00:01\nSTART 00:00:01\nTRACK MODE1_RAW RW_RAW\nDATAFILE \"a.bin\" #2352\n") + QByteArray(2 * SOUND_SECTOR_SIZE, ' '));
    write("NCloneCdFormatFuzz", "ccd", QByteArrayLiteral("[CloneCD]\nVersion=3\n[Entry 0]\nSession=1\nPoint=0xa2\nControl=0x00\nPLBA=2\n[Entry 1]\nSession=1\nPoint=0x01\nControl=0x00\nPLBA=0\n[Entry 2]\nSession=1\nPoint=0x02\nControl=0x04\nPLBA=1\n[CDText]\nEntry 0=80 00 00 00 61 00 62 00 63 00 00 00 00 00 00 00\n") + QByteArray(2 * SOUND_SECTOR_SIZE, ' '));

    // One session with one track, which starts at the start of the file
    QByteArray media = (QByteArray("MEDIA DESCRIPTOR\1\5\0\0\1\0", 22).leftJustified(80, '\0') + ToBytes(88, 4)).leftJustified(98, '\0') + QByteArray("\1\0", 2) + ToBytes(1, 4) + ToBytes(0, 4) + ToBytes(112, 4);
    media += (QByteArray("\xA9\0\x10\0\1", 5).leftJustified(12, '\0') + ToBytes(192, 4) + ToBytes(2352, 2)).leftJustified(80, '\0') + ToBytes(0, 4) + ToBytes(2, 4);
    write("NMediaDescriptorFormatFuzz", "mds", media + sectors);

    const auto wrap = [](const char* name, const QByteArray& data)
    {
        return QByteArray(name) + ToBigBytes(static_cast<quint64>(data.size()), 4) + data;
    };
    const QByteArray titles = QByteArray::fromHex("80000000") + QByteArray("a\0b\0\t\0\0\0\0\0\0\0\0\0", 14);
    const QByteArray starts = QByteArray::fromHex("01010100 00000000 01020100 00000001 01aa0100 00000002");
    const auto makeTrack = [](quint64 track, qsizetype size)
    {
        return QByteArray(12, '\0') + ToBigBytes(SOUND_SECTOR_SIZE, 2) + QByteArray::fromHex("07000000") + ToBigBytes(track * SOUND_SECTOR_SIZE, size) + ToBigBytes(track * SOUND_SECTOR_SIZE, size) + ToBigBytes((track + 1) * SOUND_SECTOR_SIZE, size);
    };
    const QByteArray discHead = QByteArray(20, '\0') + QByteArray("\1\2", 2);
    write("NNeroFormatFuzz", "new", sectors + wrap("CUEX", starts) + wrap("DAOX", discHead + makeTrack(0, 8) + makeTrack(1, 8)) + wrap("CDTX", titles) + wrap("END!", {}) + QByteArrayLiteral("NER5") + ToBigBytes(static_cast<quint64>(sectors.size()), 8));
    write("NNeroFormatFuzz", "old", sectors + wrap("ETNF", ToBigBytes(0, 4) + ToBigBytes(SOUND_SECTOR_SIZE, 4) + ToBigBytes(7, 4) + ToBigBytes(0, 8)) + wrap("DAOI", discHead + makeTrack(0, 4) + makeTrack(1, 4)) + wrap("END!", {}) + QByteArrayLiteral("NERO") + ToBigBytes(static_cast<quint64>(sectors.size()), 4));

    const QByteArray trackMark = QByteArray::fromHex("000001000000ffffffff");
    const QByteArray track = ToBytes(0, 4) + trackMark + trackMark + ToBytes(0, 4) + QByteArrayLiteral("\1a") + QByteArray(19 + 4 + 2, '\0') + ToBytes(0, 4) + ToBytes(2, 4) + QByteArray(6, '\0') + ToBytes(0, 4) + QByteArray(12, '\0') + ToBytes(0, 4) + ToBytes(2, 4) + QByteArray(16, '\0') + ToBytes(2, 4) + QByteArray(29 + 5 + 4, '\0');
    const QByteArray list = ToBytes(1, 2) + ToBytes(1, 2) + track + QByteArray(13, '\0');
    write("NDiscJugglerFormatFuzz", "cdi", sectors + list + ToBytes(0x80000006, 4) + ToBytes(static_cast<quint32>(list.size()) + 8, 4));

    // An SACD with one track of one frame that is not packed
    constexpr qsizetype DATA_SIZE = 2048;
    constexpr qsizetype MASTER = 510;
    constexpr qsizetype AREA = 512;
    constexpr qsizetype SOUND = AREA + 4;
    QByteArray image(static_cast<qsizetype>(NFuzzArchive::IMAGE_SIZE), '\0');
    const auto put = [&image](qsizetype sector, const QByteArray& data)
    {
        image.replace(sector * DATA_SIZE, data.size(), data);
    };
    put(MASTER, QByteArrayLiteral("SACDMTOC").leftJustified(64, '\0') + ToBigBytes(AREA, 4));
    put(MASTER + 1, QByteArrayLiteral("SACDText").leftJustified(16, '\0') + ToBigBytes(18, 2) + QByteArray("a\0", 2));
    QByteArray area = QByteArrayLiteral("TWOCHTOC").leftJustified(10, '\0') + ToBigBytes(4, 2);
    area = (area.leftJustified(20, '\0') + QByteArray("\4\2", 2)).leftJustified(32, '\0') + '\2';
    put(AREA, area.leftJustified(69, '\0') + QByteArray("\1\0\0", 3) + ToBigBytes(SOUND, 4) + ToBigBytes(SOUND + 5, 4));
    put(AREA + 1, QByteArrayLiteral("SACDTRL1") + ToBigBytes(SOUND, 4));
    put(AREA + 2, QByteArrayLiteral("SACDTRL2").leftJustified(8 + 1020, '\0') + QByteArray("\0\0\1", 3));
    put(AREA + 3, QByteArrayLiteral("SACDTTxt") + ToBigBytes(12, 2) + QByteArray("\0\0\1\0\0\0\1 a\0", 10));
    constexpr qsizetype FRAME_SIZE = 9408;
    constexpr qsizetype PACKET_SIZE = 1900;
    for(qsizetype pos = 0; pos < FRAME_SIZE; pos += PACKET_SIZE)
    {
        const qsizetype size = std::min(PACKET_SIZE, FRAME_SIZE - pos);
        const quint64 packet = (pos == 0 ? 0x8000U : 0U) | 2U << 11 | static_cast<quint64>(size);
        put(SOUND + pos / PACKET_SIZE, static_cast<char>(1 << 5 | (pos == 0 ? 1 << 2 : 0)) + ToBigBytes(packet, 2) + QByteArray(pos == 0 ? 3 : 0, '\0') + QByteArray(size, static_cast<char>(noise.front())));
    }
    write("NSacdFormatFuzz", "plain", NFuzzArchive::PackImage(image));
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

            Write(root + QStringLiteral("/NBrotliFuzz"), name, Join(0, NBrotliEncoder::Pack(sample, level)));
            Write(root + QStringLiteral("/NBrotliFuzz"), name + QStringLiteral("-plain"), Join(static_cast<quint8>(1 + static_cast<int>(level)), sample));

            NVectorSink bzip2Sink;
            NBzip2Encoder bzip2(level);
            bzip2.Begin(bzip2Sink);
            const NOrderedPool::NStep writeBlocks = bzip2.Encode(sample, 0, true, bzip2Sink);
            writeBlocks();
            bzip2.Finish(bzip2Sink);
            Write(root + QStringLiteral("/NBzip2Fuzz"), name, Join(0, bzip2Sink.GetBytes()));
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
    MakeImages(root, samples[2]);
    MakeMashedDisks(root);
    MakeWebFonts(root);
    MakeAnyArchives(root, samples[2]);
    MakeGameFiles(root);
    MakeInnoPrograms(root);
    MakeUnrealStores(root);
    MakeNtfsImage(root, samples[2]);
    MakeDocuments(root);
    MakePdfFiles(root);
    MakeWrappedDisks(root);
    MakeShieldFiles(root);
    MakePgpMessages(root);
    MakeKindleBooks(root);
    MakeTextFiles(root);
    MakeStuffItArchives(root);
    MakeMails(root);
    MakeBundles(root);
    MakeModels(root);
    MakeVideos(root, samples[3]);
    MakeSounds(root, samples[3]);
    MakePackedSounds(root, samples[3]);
    MakeDiscs(root, samples[3]);
    return 0;
}
