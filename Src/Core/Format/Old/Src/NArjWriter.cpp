#include "NArjWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NFilePacker.h"
#include "NLzhEncoder.h"
#include "NPackField.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 MAGIC = 0xEA60;
constexpr quint32 WINDOW_SIZE = 26624;
constexpr size_t OFFSET_SYMBOLS = 17;
constexpr unsigned OFFSET_COUNT_BITS = 5;
constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_BEST = 1;
constexpr quint8 TYPE_BINARY = 0;
constexpr quint8 TYPE_MAIN = 2;
constexpr quint8 TYPE_DIRECTORY = 3;
constexpr quint16 ATTRIBUTE_FILE = 0x20;
constexpr quint16 ATTRIBUTE_FOLDER = 0x10;

struct NArjRecord
{
    NPackItem item;
    quint8 method = METHOD_STORE;
    quint8 type = TYPE_BINARY;
    quint32 packedSize = 0;
    quint32 crc = 0;
    quint16 attributes = ATTRIBUTE_FILE;
    quint64 offset = 0;
};

std::vector<quint8> MakeHeader(const NArjRecord& record)
{
    constexpr quint8 FIXED_SIZE = 30;
    constexpr quint8 VERSION = 11;
    constexpr quint8 NEEDED_VERSION = 1;
    constexpr quint8 HOST_DOS = 0;
    constexpr quint8 FLAG_SLASHES = 0x10;
    constexpr size_t MAX_SIZE = 2600;
    const bool isMain = record.type == TYPE_MAIN;
    const quint32 time = NTimeEncoder::ToDos(record.item.modified);
    const QByteArray name = NPackField::GetDosName(record.item.path);
    NByteBuilder body;
    body.AddU8(FIXED_SIZE);
    body.AddU8(VERSION);
    body.AddU8(NEEDED_VERSION);
    body.AddU8(HOST_DOS);
    body.AddU8(FLAG_SLASHES);
    body.AddU8(record.method);
    body.AddU8(record.type);
    body.AddU8(0);
    body.AddLe(time);
    body.AddLe(isMain ? time : record.packedSize); // the main header has another time here
    body.AddLe(isMain ? quint32{ 0 } : NPackField::Fit<quint32>(record.item.size));
    body.AddLe(record.crc);
    body.AddLe(static_cast<quint16>(isMain ? 0 : NPackField::GetDosName(record.item.path.left(record.item.path.lastIndexOf(QLatin1Char('/')) + 1)).size())); // where the name starts
    body.AddLe(record.attributes);
    body.AddLe(quint16{ 0 });
    body.AddBytes(name);
    body.AddU8(0);
    body.AddU8(0); // the comment
    if(body.GetBytes().size() > MAX_SIZE)
    {
        ThrowUnsupported(record.item.path);
    }
    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddLe(static_cast<quint16>(body.GetBytes().size()));
    header.AddBytes(body.GetBytes());
    header.AddLe(NCrc32::Update(0, body.GetBytes().data(), body.GetBytes().size()));
    header.AddLe(quint16{ 0 }); // no extended header
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}

QStringList NArjWriter::GetSuffixes() const
{
    return { QStringLiteral("arj") };
}

void NArjWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NArjRecord mainRecord;
    mainRecord.item.path = out.GetPath().section(QLatin1Char('/'), -1);
    mainRecord.item.modified = QDateTime::currentDateTime();
    mainRecord.type = TYPE_MAIN;
    mainRecord.attributes = 0;
    out.Write(MakeHeader(mainRecord));

    std::vector<NArjRecord> records(static_cast<size_t>(job.items.size()));
    NFilePacker packer(input, out);
    for(size_t index = 0; index < records.size(); index++)
    {
        NArjRecord& record = records[index];
        record.item = job.items[static_cast<qsizetype>(index)];
        if(record.item.IsLink())
        {
            ThrowUnsupported(QStringLiteral("ARJ: ") + record.item.path);
        }
        record.type = record.item.isDirectory ? TYPE_DIRECTORY : TYPE_BINARY;
        record.attributes = record.item.isDirectory ? ATTRIBUTE_FOLDER : ATTRIBUTE_FILE;
        NFilePacker::NFile file;
        if(record.item.isDirectory)
        {
            record.item.made = QByteArray();
            record.item.size = 0;
        }
        else
        {
            file.makeEncoder = [level = job.level]
            {
                return std::make_unique<NLzhEncoder>(level, NLzhEncoder::NStyle{ WINDOW_SIZE, OFFSET_SYMBOLS, OFFSET_COUNT_BITS, false });
            };
        }
        file.begin = [&record, &out](bool isPacked)
        {
            record.method = isPacked ? METHOD_BEST : METHOD_STORE;
            record.offset = out.GetPos();
            out.Write(MakeHeader(record));
        };
        file.look = [&record](std::span<const quint8> original)
        {
            record.crc = NCrc32::Update(record.crc, original.data(), original.size());
        };
        file.end = [&record, &out](const NFilePacker::NPlace& place)
        {
            record.packedSize = NPackField::Fit<quint32>(place.size);
            out.WriteAt(record.offset, MakeHeader(record));
        };
        packer.Add(record.item, std::move(file));
    }
    packer.Finish();
    NByteBuilder end;
    end.AddLe(MAGIC);
    end.AddLe(quint16{ 0 });
    out.Write(end.GetBytes());
}

}
