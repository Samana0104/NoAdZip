#include "NZooWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NFilePacker.h"
#include "NLzhEncoder.h"
#include "NPackField.h"
#include "NShortNames.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0xFDC4A7DC;
constexpr quint8 MAJOR_VERSION = 2;
constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_LZH = 2;
constexpr unsigned WINDOW_BITS = 13;
constexpr qsizetype MAX_NAME_SIZE = 255;

QByteArray GetLeader()
{
    return QByteArrayLiteral("@)#(\0"); // before the data of every file
}

struct NZooRecord
{
    NPackItem item;
    QByteArray shortName;
    quint8 method = METHOD_STORE;
    quint32 packedSize = 0;
    quint16 crc = 0;
    quint64 offset = 0;
};

// next: where the next entry starts. The last entry is empty and has 0.
std::vector<quint8> MakeEntry(const NZooRecord& record, quint32 next)
{
    constexpr quint8 TYPE_WITH_NAMES = 2;
    constexpr qsizetype SHORT_NAME_SIZE = 13;
    constexpr quint8 UNKNOWN_TIME_ZONE = 127;
    constexpr quint8 HAS_MODE = 0x40; // in the highest byte of the mode
    constexpr quint16 MODE_FILE = 0644;
    constexpr quint16 MODE_PROGRAM = 0755;
    constexpr size_t CRC_POS = 54;
    const bool isEnd = next == 0;
    const QByteArray path = record.item.path.toUtf8();
    const qsizetype slash = path.lastIndexOf('/');
    const auto terminate = [](const QByteArray& text)
    {
        return text.isEmpty() ? QByteArray() : text + '\0';
    };
    const QByteArray name = terminate(path.mid(slash + 1));
    const QByteArray directory = terminate(path.left(std::max<qsizetype>(slash, 0)));
    if(name.size() > MAX_NAME_SIZE || directory.size() > MAX_NAME_SIZE)
    {
        ThrowUnsupported(record.item.path);
    }
    NByteBuilder more;
    more.AddU8(static_cast<quint8>(name.size()));
    more.AddU8(static_cast<quint8>(directory.size()));
    more.AddBytes(name);
    more.AddBytes(directory);
    more.AddLe(quint16{ 0 }); // Unix
    more.AddLe(record.item.isExecutable ? MODE_PROGRAM : MODE_FILE);
    more.AddU8(HAS_MODE);

    const quint32 time = NTimeEncoder::ToDos(record.item.modified);
    NByteBuilder entry;
    entry.AddLe(MAGIC);
    entry.AddU8(TYPE_WITH_NAMES);
    entry.AddU8(record.method);
    entry.AddLe(next);
    const quint64 entrySize = CRC_POS + sizeof(quint16) + more.GetBytes().size();
    entry.AddLe(isEnd ? quint32{ 0 } : NPackField::Fit<quint32>(record.offset + entrySize + static_cast<quint64>(GetLeader().size())));
    entry.AddLe(static_cast<quint16>(time >> 16));
    entry.AddLe(static_cast<quint16>(time));
    entry.AddLe(record.crc);
    entry.AddLe(NPackField::Fit<quint32>(record.item.size));
    entry.AddLe(record.packedSize);
    entry.AddU8(MAJOR_VERSION);
    entry.AddU8(0);
    entry.AddU8(0); // not deleted
    entry.AddU8(0);
    entry.AddLe(quint32{ 0 }); // no comment
    entry.AddLe(quint16{ 0 });
    entry.AddBytes(NPackField::Pad(record.shortName, SHORT_NAME_SIZE));
    entry.AddLe(static_cast<quint16>(isEnd ? 0 : more.GetBytes().size()));
    entry.AddU8(UNKNOWN_TIME_ZONE);
    entry.AddLe(quint16{ 0 });
    if(!isEnd)
    {
        entry.AddBytes(more.GetBytes());
    }
    std::vector<quint8> bytes = entry.GetBytes();
    qToLittleEndian(NCrc16Checksum::Calculate(0, bytes.data(), bytes.size()), bytes.data() + CRC_POS);
    return bytes;
}

}

QStringList NZooWriter::GetSuffixes() const
{
    return { QStringLiteral("zoo") };
}

void NZooWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 HEADER_SIZE = 42;
    constexpr qsizetype TEXT_SIZE = 20;
    NByteBuilder header;
    header.AddBytes(NPackField::Pad(QByteArrayLiteral("ZOO 2.10 Archive.\x1A"), TEXT_SIZE));
    header.AddLe(MAGIC);
    header.AddLe(HEADER_SIZE);
    header.AddLe(~HEADER_SIZE + 1); // the same as a negative number
    header.AddU8(MAJOR_VERSION);
    header.AddU8(0);
    header.AddU8(1);            // kind of header
    header.AddLe(quint32{ 0 }); // no comment
    header.AddLe(quint16{ 0 });
    header.AddU8(1); // old versions of files are not kept
    out.Write(header.GetBytes());

    std::vector<NZooRecord> records(static_cast<size_t>(job.items.size()));
    QHash<QString, NShortNames> names; // for each folder
    NFilePacker packer(input, out);
    for(size_t index = 0; index < records.size(); index++)
    {
        NZooRecord& record = records[index];
        record.item = job.items[static_cast<qsizetype>(index)];
        if(record.item.IsLink())
        {
            ThrowUnsupported(QStringLiteral("ZOO: ") + record.item.path);
        }
        if(record.item.isDirectory)
        {
            continue;
        }
        record.shortName = names[record.item.path.section(QLatin1Char('/'), 0, -2)].AddText(record.item.path.section(QLatin1Char('/'), -1));
        NFilePacker::NFile file;
        file.makeEncoder = [level = job.level]
        {
            NLzhEncoder::NStyle style = NLzhEncoder::GetStyle(WINDOW_BITS);
            style.hasEnd = true;
            return std::make_unique<NLzhEncoder>(level, style);
        };
        file.begin = [&record, &out](bool isPacked)
        {
            record.method = isPacked ? METHOD_LZH : METHOD_STORE;
            record.offset = out.GetPos();
            out.Write(MakeEntry(record, 1)); // The place of the next one is not known yet.
            out.Write(GetLeader());
        };
        file.look = [&record](std::span<const quint8> original)
        {
            record.crc = NCrc16Checksum::Calculate(record.crc, original.data(), original.size());
        };
        file.end = [&record, &out](const NFilePacker::NPlace& place)
        {
            record.packedSize = NPackField::Fit<quint32>(place.size);
            out.WriteAt(record.offset, MakeEntry(record, NPackField::Fit<quint32>(out.GetPos())));
        };
        packer.Add(record.item, std::move(file));
    }
    packer.Finish();
    out.Write(MakeEntry(NZooRecord(), 0));
}

}
