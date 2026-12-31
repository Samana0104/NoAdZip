#include "NAlzWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCountingSink.h"
#include "NCrcEncoder.h"
#include "NDeflateEncoder.h"
#include "NNameDecoder.h"
#include "NParallelEncoder.h"
#include "NTimeEncoder.h"
#include "NZipCryptoSink.h"
#include "NZipCryptoSource.h"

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
constexpr quint8 FLAG_ENCRYPTED = 0x01;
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
    bool isEncrypted = false;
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
    header.AddU8(static_cast<quint8>(width << 4 | (record.isEncrypted ? FLAG_ENCRYPTED : 0))); // bytes in the size fields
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

quint32 GetCrc(NByteSource& source)
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    quint32 crc = 0;
    size_t count = source.Read(buffer.data(), buffer.size());
    while(count > 0)
    {
        crc = NCrc32::Update(crc, buffer.data(), count);
        count = source.Read(buffer.data(), buffer.size());
    }
    return crc;
}

NAlzRecord MakeRecord(const NPackItem& item, bool isEncrypted)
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
    record.isEncrypted = isEncrypted && record.size > 0;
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
    return true;
}

void NAlzWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NByteBuilder start;
    start.AddLe(MAGIC_ARCHIVE);
    start.AddLe(VERSION);
    out.Write(start.GetBytes());

    // Other programs for this format use the Korean code page.
    const QByteArray password = NNameDecoder::Encode(job.password, NNameDecoder::KOREAN).value_or(job.password.toUtf8());
    struct NChain
    {
        NChain(const NPackItem& item, NPackLevel level, const NPackMonitor& monitor, NByteSink& sink, const QByteArray& password)
            : record(MakeRecord(item, !password.isEmpty()))
            , counter(sink)
            , encoder(std::make_unique<NDeflateEncoder>(level), monitor)
            , encrypted(counter, password)
        {
        }

        NAlzRecord record;
        NCountingSink counter;
        NCrcEncoder encoder;
        NZipCryptoSink encrypted;
    };
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const NPackItem& item : job.items)
    {
        const auto chain = std::make_shared<NChain>(item, job.level, input.GetMonitor(), out, password);
        pool.AddStep([chain, &out]
                     {
                         chain->record.offset = out.GetPos();
                         out.Write(MakeHeader(chain->record));
                     });
        if(chain->record.size == 0)
        {
            continue;
        }
        if(chain->record.isEncrypted)
        {
            // The checksum is needed to check the password, so the file is read twice.
            pool.AddStep([chain, crc = GetCrc(*input.Open(item))]
                         {
                             chain->encrypted.Begin(static_cast<quint8>(crc >> 24));
                         });
        }
        NByteSink& target = chain->record.isEncrypted ? static_cast<NByteSink&>(chain->encrypted) : chain->counter;
        const NSourcePtr source = input.Open(item);
        NParallelEncoder::Add(*source, chain->encoder, target, pool);
        pool.AddStep([chain, &out]
                     {
                         chain->record.crc = chain->encoder.GetCrc();
                         chain->record.packedSize = chain->counter.GetCount() - (chain->record.isEncrypted ? NZipCryptoSource::HEADER_SIZE : 0);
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
