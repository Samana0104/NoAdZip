#include "NArcWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NFilePacker.h"
#include "NLzwEncoder.h"
#include "NPackField.h"
#include "NShortNames.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 ENTRY_MARK = 0x1A;
constexpr quint8 METHOD_END = 0;
constexpr quint8 METHOD_STORE = 2;
constexpr quint8 METHOD_SQUASH = 9;
constexpr unsigned SQUASH_BITS = 13;

struct NArcRecord
{
    QByteArray name;
    quint32 time = 0;
    quint32 size = 0;
    quint8 method = METHOD_STORE;
    quint32 packedSize = 0;
    quint16 crc = 0;
    quint64 offset = 0;
};

std::vector<quint8> MakeHeader(const NArcRecord& record)
{
    constexpr qsizetype NAME_SIZE = 13;
    NByteBuilder header;
    header.AddU8(ENTRY_MARK);
    header.AddU8(record.method);
    header.AddBytes(NPackField::Pad(record.name, NAME_SIZE));
    header.AddLe(record.packedSize);
    header.AddLe(static_cast<quint16>(record.time >> 16));
    header.AddLe(static_cast<quint16>(record.time));
    header.AddLe(record.crc);
    header.AddLe(record.size);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}

QStringList NArcWriter::GetSuffixes() const
{
    return { QStringLiteral("arc"), QStringLiteral("ark") };
}

void NArcWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QList<NPackItem> items = job.GetFiles();
    std::vector<NArcRecord> records(static_cast<size_t>(items.size()));
    NShortNames names;
    NFilePacker packer(input, out);
    for(size_t index = 0; index < records.size(); index++)
    {
        const NPackItem& item = items[static_cast<qsizetype>(index)];
        NArcRecord& record = records[index];
        record.name = names.AddText(item.path.section(QLatin1Char('/'), -1));
        record.time = NTimeEncoder::ToDos(item.modified);
        record.size = NPackField::Fit<quint32>(item.size);
        NFilePacker::NFile file;
        file.makeEncoder = []
        {
            return std::make_unique<NLzwEncoder>(SQUASH_BITS);
        };
        file.begin = [&record, &out](bool isPacked)
        {
            record.method = isPacked ? METHOD_SQUASH : METHOD_STORE;
            record.offset = out.GetPos();
            out.Write(MakeHeader(record));
        };
        file.look = [&record](std::span<const quint8> original)
        {
            record.crc = NCrc16Checksum::Calculate(record.crc, original.data(), original.size());
        };
        file.end = [&record, &out](const NFilePacker::NPlace& place)
        {
            record.packedSize = NPackField::Fit<quint32>(place.size);
            out.WriteAt(record.offset, MakeHeader(record));
        };
        packer.Add(item, std::move(file));
    }
    packer.Finish();
    out.Write(std::vector<quint8>{ ENTRY_MARK, METHOD_END });
}

}
