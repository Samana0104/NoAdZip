#include "NAlzWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCountingSink.h"
#include "NCrcEncoder.h"
#include "NDeflateEncoder.h"
#include "NNameDecoder.h"
#include "NParallelEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_ARCHIVE = 0x015A4C41; // "ALZ\x01"
constexpr quint32 MAGIC_FILE = 0x015A4C42;    // "BLZ\x01"
constexpr quint32 MAGIC_DIRECTORY = 0x015A4C43;
constexpr quint32 MAGIC_END = 0x025A4C43;
constexpr quint32 VERSION = 10;
constexpr quint8 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint8 ATTRIBUTE_FILE = 0x20;
constexpr quint8 METHOD_DEFLATE = 2;
constexpr quint64 LARGE_SIZE = 0xF0000000; // may need more than 32 bits after packing

// What the header of a file says
struct NAlzRecord
{
    QByteArray name;
    quint8 attributes = ATTRIBUTE_FILE;
    quint32 time = 0;
    quint32 crc = 0;
    quint64 size = 0;
    quint64 packedSize = 0;
    quint64 offset = 0;
};

std::vector<quint8> MakeHeader(const NAlzRecord& record)
{
    const bool isLarge = record.size >= LARGE_SIZE;
    const size_t width = record.size == 0 ? 0 : isLarge ? sizeof(quint64)
                                                        : sizeof(quint32);
    NByteBuilder header;
    header.AddLe(MAGIC_FILE);
    header.AddLe(static_cast<quint16>(record.name.size()));
    header.AddU8(record.attributes);
    header.AddLe(record.time);
    header.AddU8(static_cast<quint8>(width << 4)); // bytes in the size fields
    header.AddU8(0);
    if(width > 0)
    {
        header.AddU8(METHOD_DEFLATE);
        header.AddU8(0);
        header.AddLe(record.crc);
        for(const quint64 value : { record.packedSize, record.size })
        {
            if(isLarge)
            {
                header.AddLe(value);
            }
            else
            {
                header.AddLe(static_cast<quint32>(value));
            }
        }
    }
    header.AddBytes(record.name);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

NAlzRecord MakeRecord(const NPackItem& item)
{
    const std::optional<QByteArray> name = NNameDecoder::Encode(item.path, NNameDecoder::KOREAN);
    if(!name || item.IsLink() || name->size() > std::numeric_limits<quint16>::max())
    {
        ThrowUnsupported(QStringLiteral("ALZ: ") + item.path);
    }
    NAlzRecord record;
    record.name = *name;
    record.attributes = item.isDirectory ? ATTRIBUTE_DIRECTORY : ATTRIBUTE_FILE;
    record.time = NTimeEncoder::ToDos(item.modified);
    record.size = NPackInput::GetSize(item);
    return record;
}

}

QStringList NAlzWriter::GetSuffixes() const
{
    return { QStringLiteral("alz") };
}

bool NAlzWriter::CanPackMany() const
{
    return true;
}

bool NAlzWriter::CanEncrypt() const
{
    return false;
}

void NAlzWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NByteBuilder start;
    start.AddLe(MAGIC_ARCHIVE);
    start.AddLe(VERSION);
    out.Write(start.GetBytes());

    struct NChain
    {
        NChain(const NPackItem& item, NPackLevel level, const NPackMonitor& monitor, NByteSink& sink)
            : record(MakeRecord(item))
            , counter(sink)
            , encoder(std::make_unique<NDeflateEncoder>(level), monitor)
        {
        }

        NAlzRecord record;
        NCountingSink counter;
        NCrcEncoder encoder;
    };
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const NPackItem& item : job.items)
    {
        const auto chain = std::make_shared<NChain>(item, job.level, input.GetMonitor(), out);
        pool.AddStep([chain, &out]
                     {
                         chain->record.offset = out.GetPos();
                         out.Write(MakeHeader(chain->record));
                     });
        if(chain->record.size == 0)
        {
            continue;
        }
        const NSourcePtr source = input.Open(item);
        NParallelEncoder::Add(*source, chain->encoder, chain->counter, pool);
        pool.AddStep([chain, &out]
                     {
                         chain->record.crc = chain->encoder.GetCrc();
                         chain->record.packedSize = chain->counter.GetCount();
                         out.WriteAt(chain->record.offset, MakeHeader(chain->record));
                     });
    }
    pool.Finish();

    NByteBuilder end;
    end.AddLe(MAGIC_DIRECTORY);
    end.AddLe(quint64{ 0 });
    end.AddLe(MAGIC_END);
    out.Write(end.GetBytes());
}

}
