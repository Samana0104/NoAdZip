#include "NDmgWriter.h"

#include <QUuid>

#include "NByteBuilder.h"
#include "NBzip2Encoder.h"
#include "NChunkPacker.h"
#include "NCrc32.h"
#include "NDiskLayout.h"
#include "NIsoWriter.h"
#include "NParallelEncoder.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr quint64 CHUNK_SECTORS = 1024;
constexpr quint32 METHOD_ZERO = 0;
constexpr quint32 METHOD_STORED = 1;
constexpr quint32 METHOD_ZLIB = 0x80000005;
constexpr quint32 METHOD_BZIP2 = 0x80000006;
constexpr quint32 METHOD_END = 0xFFFFFFFF;

struct NDmgChunk
{
    quint32 method = METHOD_STORED;
    quint64 sector = 0;
    quint64 sectorCount = 0;
    quint64 offset = 0;
    quint64 size = 0;
};

// A kind, a size in bits, and room for 128 bytes
void AddChecksum(NByteBuilder& builder, quint32 crc)
{
    constexpr quint32 KIND_CRC32 = 2;
    constexpr quint32 BIT_COUNT = 32;
    constexpr size_t FIELD_SIZE = 128;
    builder.AddBe(KIND_CRC32);
    builder.AddBe(BIT_COUNT);
    builder.AddBe(crc);
    builder.AddBytes(std::vector<quint8>(FIELD_SIZE - sizeof(quint32)));
}

QByteArray MakeTable(const std::vector<NDmgChunk>& chunks, quint64 sectorCount, quint32 crc)
{
    constexpr quint32 BUFFER_SECTORS = CHUNK_SECTORS + 8; // what a program needs for unpacking
    NByteBuilder table;
    table.AddBytes(QByteArrayLiteral("mish"));
    table.AddBe(quint32{ 1 });
    table.AddBe(quint64{ 0 }); // the first sector
    table.AddBe(sectorCount);
    table.AddBe(quint64{ 0 });
    table.AddBe(BUFFER_SECTORS);
    table.AddBe(quint32{ 0 });
    table.AddBytes(std::vector<quint8>(24));
    AddChecksum(table, crc);
    table.AddBe(static_cast<quint32>(chunks.size()));
    for(const NDmgChunk& chunk : chunks)
    {
        table.AddBe(chunk.method);
        table.AddBe(quint32{ 0 });
        table.AddBe(chunk.sector);
        table.AddBe(chunk.sectorCount);
        table.AddBe(chunk.offset);
        table.AddBe(chunk.size);
    }
    const std::vector<quint8>& bytes = table.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

QByteArray MakeList(const QByteArray& table)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                             "<!DOCTYPE plist PUBLIC \"-//Apple Computer//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                             "<plist version=\"1.0\">\n<dict>\n\t<key>resource-fork</key>\n\t<dict>\n\t\t<key>blkx</key>\n\t\t<array>\n\t\t\t<dict>\n"
                             "\t\t\t\t<key>Attributes</key>\n\t\t\t\t<string>0x0050</string>\n\t\t\t\t<key>CFName</key>\n\t\t\t\t<string>whole disk (unknown partition : 0)</string>\n"
                             "\t\t\t\t<key>Data</key>\n\t\t\t\t<data>\n") +
           table.toBase64() + QByteArrayLiteral("\n\t\t\t\t</data>\n\t\t\t\t<key>ID</key>\n\t\t\t\t<string>0</string>\n\t\t\t\t<key>Name</key>\n\t\t\t\t<string>whole disk (unknown partition : 0)</string>\n"
                                                "\t\t\t</dict>\n\t\t</array>\n\t</dict>\n</dict>\n</plist>\n");
}

}

QStringList NDmgWriter::GetSuffixes() const
{
    return { QStringLiteral("dmg") };
}

QList<NPackSlot> NDmgWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NDmgWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NDmgWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 4;
    constexpr quint32 HEADER_SIZE = 512;
    constexpr quint32 KIND_WHOLE_DISK = 1;
    NPackLayout disk = NDiskLayout::IsImage(job.items) ? NDiskLayout::Make(job, NDiskTable::NONE, false) : NIsoWriter::MakeLayout(job.items);
    disk.Align(SECTOR_SIZE);
    const bool isBest = job.level == NPackLevel::BEST;
    std::vector<NDmgChunk> chunks;
    quint32 crc = 0;
    quint32 packedCrc = 0;
    quint64 sector = 0;
    const NSourcePtr source = disk.Open(input);
    const auto pack = [isBest, level = job.level](std::span<const quint8> data)
    {
        std::vector<quint8> packed;
        if(isBest)
        {
            NBzip2Encoder encoder(level);
            packed = NParallelEncoder::Pack(data, encoder);
        }
        else
        {
            packed = NZlibEncoder::Pack(data, level);
        }
        return packed;
    };
    const auto use = [&](std::span<const quint8> data, std::vector<quint8>& packed)
    {
        const bool isZero = std::ranges::all_of(data, [](quint8 value)
                                                {
                                                    return value == 0;
                                                });
        const std::span<const quint8> stored = isZero ? std::span<const quint8>() : packed.empty() ? data
                                                                                                   : std::span<const quint8>(packed);
        const quint32 method = isZero ? METHOD_ZERO : packed.empty() ? METHOD_STORED
                                                  : isBest           ? METHOD_BZIP2
                                                                     : METHOD_ZLIB;
        chunks.push_back({ method, sector, data.size() / SECTOR_SIZE, out.GetPos(), stored.size() });
        crc = NCrc32::Update(crc, data.data(), data.size());
        packedCrc = NCrc32::Update(packedCrc, stored.data(), stored.size());
        out.Write(stored);
        sector += data.size() / SECTOR_SIZE;
    };
    NChunkPacker::Run(*source, CHUNK_SECTORS * SECTOR_SIZE, nullptr, pack, use);
    const quint64 dataSize = out.GetPos();
    chunks.push_back({ METHOD_END, sector, 0, dataSize, 0 });

    const QByteArray list = MakeList(MakeTable(chunks, sector, crc));
    out.Write(list);
    NByteBuilder crcs; // the checksum of all checksums
    crcs.AddBe(crc);
    NByteBuilder trailer;
    trailer.AddBytes(QByteArrayLiteral("koly"));
    trailer.AddBe(VERSION);
    trailer.AddBe(HEADER_SIZE);
    trailer.AddBe(quint32{ 1 }); // flags
    trailer.AddBe(quint64{ 0 });
    trailer.AddBe(quint64{ 0 }); // the start and the size of the data
    trailer.AddBe(dataSize);
    trailer.AddBe(quint64{ 0 }); // the same for the old kind of tables
    trailer.AddBe(quint64{ 0 });
    trailer.AddBe(quint32{ 1 }); // parts of the file
    trailer.AddBe(quint32{ 1 });
    trailer.AddBytes(QUuid::createUuid().toRfc4122());
    AddChecksum(trailer, packedCrc);
    trailer.AddBe(dataSize);
    trailer.AddBe(static_cast<quint64>(list.size()));
    trailer.AddBytes(std::vector<quint8>(120));
    AddChecksum(trailer, NCrc32::Update(0, crcs.GetBytes().data(), crcs.GetBytes().size()));
    trailer.AddBe(KIND_WHOLE_DISK);
    trailer.AddBe(sector);
    trailer.Pad(HEADER_SIZE);
    out.Write(trailer.GetBytes());
}

}
