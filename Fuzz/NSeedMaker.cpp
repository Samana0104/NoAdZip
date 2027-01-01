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
#include "NAlzWriter.h"
#include "NBzip2Encoder.h"
#include "NDeflateEncoder.h"
#include "NEggWriter.h"
#include "NFirmwareWriter.h"
#include "NFlacWriter.h"
#include "NFuzzArchive.h"
#include "NLzmaPacker.h"
#include "NMonkeyWriter.h"
#include "NMp4Writer.h"
#include "NMpegWriter.h"
#include "NOggWriter.h"
#include "NOpusPacker.h"
#include "NParamWriter.h"
#include "NPsarcWriter.h"
#include "NShortenWriter.h"
#include "NTtaWriter.h"
#include "NUbiWriter.h"
#include "NVectorSink.h"
#include "NVolumeWriter.h"
#include "NWavpackWriter.h"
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
    const auto write = [&](const NArchiveWriter& writer, const QString& fuzzer, const QList<NPackItem>& items, bool hasBlocks)
    {
        NPackJob job;
        job.suffix = writer.GetSuffixes().first();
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
                WriteBytes(root + QLatin1Char('/') + fuzzer, QStringLiteral("made") + value, hasBlocks ? NFuzzArchive::PackBlocks(image) : image);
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
    write(NUbiWriter(), QStringLiteral("NUbiFormatFuzz"), filesAndLink, true);
    write(NPsarcWriter(), QStringLiteral("NPsarcFormatFuzz"), files, false);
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

QByteArray ToBytes(quint32 number, qsizetype size)
{
    std::array<char, sizeof(quint32)> bytes;
    qToLittleEndian(number, bytes.data());
    return { bytes.data(), size };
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
    MakeNtfsImage(root, samples[2]);
    MakeDocuments(root);
    MakeModels(root);
    MakeVideos(root, samples[3]);
    MakeSounds(root, samples[3]);
    MakePackedSounds(root, samples[3]);
    MakeDiscs(root, samples[3]);
    return 0;
}
