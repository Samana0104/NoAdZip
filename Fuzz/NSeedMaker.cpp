#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

#include "N7zWriter.h"
#include "NAlzWriter.h"
#include "NBzip2Encoder.h"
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
    MakeNtfsImage(root, samples[2]);
    MakeDocuments(root);
    MakeModels(root);
    return 0;
}
