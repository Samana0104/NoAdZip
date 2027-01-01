#include "NSqzWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NPackField.h"
#include "NTimeEncoder.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

std::vector<quint8> MakeHeader(const NPackItem& item, quint32 size, quint32 crc)
{
    constexpr quint8 METHOD_STORE = 0;
    constexpr quint8 ATTRIBUTE_FOLDER = 0x10;
    constexpr quint8 ATTRIBUTE_FILE = 0x20;
    NByteBuilder body;
    body.AddU8(METHOD_STORE);
    body.AddLe(size);
    body.AddLe(size);
    body.AddLe(NTimeEncoder::ToDos(item.modified));
    body.AddU8(item.isDirectory ? ATTRIBUTE_FOLDER : ATTRIBUTE_FILE);
    body.AddLe(crc);
    body.AddBytes(NPackField::GetDosName(item.path));
    const std::vector<quint8>& bytes = body.GetBytes();
    if(bytes.size() > std::numeric_limits<quint8>::max())
    {
        ThrowUnsupported(item.path);
    }
    NByteBuilder header;
    header.AddU8(static_cast<quint8>(bytes.size()));
    header.AddU8(std::accumulate(bytes.begin(), bytes.end(), quint8{ 0 }, [](quint8 total, quint8 value)
                                 {
                                     return static_cast<quint8>(total + value);
                                 }));
    header.AddBytes(bytes);
    std::vector<quint8> result = header.GetBytes();
    return result;
}

}

QStringList NSqzWriter::GetSuffixes() const
{
    return { QStringLiteral("sqz") };
}

void NSqzWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(QByteArrayLiteral("HLSQZ1\0\0"));
    for(const NPackItem& item : job.items)
    {
        if(item.IsLink())
        {
            ThrowUnsupported(QStringLiteral("SQZ: ") + item.path);
        }
        const quint32 size = item.isDirectory ? 0 : NPackField::Fit<quint32>(item.size);
        const quint64 offset = out.GetPos();
        out.Write(MakeHeader(item, size, 0));
        if(size == 0)
        {
            continue;
        }
        quint32 crc = 0;
        NWatchSink sink(out, [&crc](std::span<const quint8> data)
                        {
                            crc = NCrc32::Update(crc, data.data(), data.size());
                        });
        input.Copy(item, sink);
        out.WriteAt(offset, MakeHeader(item, size, crc));
    }
    out.Write(std::vector<quint8>{ 0 });
}

}
