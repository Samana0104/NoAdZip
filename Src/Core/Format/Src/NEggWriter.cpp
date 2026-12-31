#include "NEggWriter.h"

#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NDeflateEncoder.h"
#include "NSaltedSink.h"
#include "NTimeEncoder.h"
#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_ARCHIVE = 0x41474745; // "EGGA"
constexpr quint32 MAGIC_FILE = 0x0A8590E3;
constexpr quint32 MAGIC_NAME = 0x0A8591AC;
constexpr quint32 MAGIC_WINDOWS = 0x2C86950B;
constexpr quint32 MAGIC_POSIX = 0x1EE922E5;
constexpr quint32 MAGIC_ENCRYPTION = 0x08D1470F;
constexpr quint8 CIPHER_AES_256 = 2;
constexpr quint32 MAGIC_BLOCK = 0x02B50C13;
constexpr quint32 MAGIC_END = 0x08E28222;
constexpr quint16 VERSION = 0x0100;
constexpr quint8 WINDOWS_DIRECTORY = 0x80;
constexpr quint32 MODE_EXECUTABLE = 0100755;
constexpr quint32 MODE_LINK = 0120777;
constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_DEFLATE = 1;
constexpr quint64 BLOCK_SIZE = 4 * 1024 * 1024; // the blocks do not depend on each other

// Encrypts a file. The salt and the checksum are in its header, unlike in zip.
class NEggEncryption final
{
public:
    static constexpr quint64 HEADER_SIZE = NSaltedSink::ADDED_SIZE;

    // Slow, because the key is made from the password here.
    explicit NEggEncryption(const QByteArray& password)
        : sink(this->bytes, password)
        , start(this->bytes.GetBytes())
    {
        this->bytes.GetBytes().clear();
    }

    [[nodiscard]] const std::vector<quint8>& GetStart() const
    {
        return this->start;
    }

    void Write(const std::vector<quint8>& data, NByteSink& out)
    {
        this->sink.Write(data);
        out.Write(this->bytes.GetBytes());
        this->bytes.GetBytes().clear();
    }

    [[nodiscard]] const std::vector<quint8>& GetChecksum()
    {
        this->sink.Finish();
        const std::vector<quint8>& checksum = this->bytes.GetBytes();
        return checksum;
    }

private:
    NVectorSink bytes;
    NSaltedSink sink;
    std::vector<quint8> start;
};

std::vector<quint8> MakeFileHeader(const NPackItem& item, quint32 id, const NEggEncryption* encryption)
{
    const QByteArray name = item.path.toUtf8();
    if(name.size() > std::numeric_limits<quint16>::max())
    {
        ThrowUnsupported(item.path);
    }
    NByteBuilder header;
    header.AddLe(MAGIC_FILE);
    header.AddLe(id);
    header.AddLe(NPackInput::GetSize(item));
    header.AddLe(MAGIC_NAME);
    header.AddU8(0);
    header.AddLe(static_cast<quint16>(name.size()));
    header.AddBytes(name);
    if(item.isExecutable || item.IsLink())
    {
        header.AddLe(MAGIC_POSIX);
        header.AddU8(0);
        header.AddLe(quint16{ 20 });
        header.AddLe(item.IsLink() ? MODE_LINK : MODE_EXECUTABLE);
        header.AddLe(quint64{ 0 }); // owner
        header.AddLe(static_cast<quint64>(NTimeEncoder::ToUnix(item.modified)));
    }
    else
    {
        header.AddLe(MAGIC_WINDOWS);
        header.AddU8(0);
        header.AddLe(quint16{ 9 });
        header.AddLe(NTimeEncoder::ToFileTime(item.modified));
        header.AddU8(item.isDirectory ? WINDOWS_DIRECTORY : 0);
    }
    if(encryption)
    {
        // The last field, so that the checksum is easy to find when it is known.
        header.AddLe(MAGIC_ENCRYPTION);
        header.AddU8(0);
        header.AddLe(static_cast<quint16>(1 + NEggEncryption::HEADER_SIZE));
        header.AddU8(CIPHER_AES_256);
        header.AddBytes(encryption->GetStart());
        header.AddBytes(QByteArray(static_cast<qsizetype>(NEggEncryption::HEADER_SIZE - encryption->GetStart().size()), '\0'));
    }
    header.AddLe(MAGIC_END);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}

QStringList NEggWriter::GetSuffixes() const
{
    return { QStringLiteral("egg") };
}

bool NEggWriter::CanPackMany() const
{
    return true;
}

bool NEggWriter::CanEncrypt() const
{
    return true;
}

void NEggWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NByteBuilder start;
    start.AddLe(MAGIC_ARCHIVE);
    start.AddLe(VERSION);
    start.AddLe(QRandomGenerator::global()->generate());
    start.AddLe(quint32{ 0 });
    start.AddLe(MAGIC_END);
    out.Write(start.GetBytes());

    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    quint32 id = 0;
    for(const NPackItem& item : job.items)
    {
        quint64 left = NPackInput::GetSize(item);
        struct NChain
        {
            std::optional<NEggEncryption> encryption;
            quint64 checksumPos = 0;
        };
        const auto chain = std::make_shared<NChain>();
        const bool isEncrypted = left > 0 && !job.password.isEmpty();
        pool.Add([chain, isEncrypted, &item, id = id++, &job, &out]
                 {
                     if(isEncrypted)
                     {
                         chain->encryption.emplace(job.password.toUtf8());
                     }
                     return [chain, header = MakeFileHeader(item, id, isEncrypted ? &*chain->encryption : nullptr), &out]
                     {
                         out.Write(header);
                         if(chain->encryption)
                         {
                             chain->checksumPos = out.GetPos() - sizeof(MAGIC_END) - (NEggEncryption::HEADER_SIZE - chain->encryption->GetStart().size());
                         }
                     };
                 });
        const NSourcePtr source = left > 0 ? input.Open(item) : nullptr;
        while(left > 0)
        {
            const auto data = std::make_shared<std::vector<quint8>>(static_cast<size_t>(std::min(left, BLOCK_SIZE)));
            source->ReadExact(data->data(), data->size());
            left -= data->size();
            pool.Add([chain, data, level = job.level, &input, &out]() -> NOrderedPool::NStep
                     {
                         std::vector<quint8> packed = NDeflateEncoder::Pack(*data, 0, true, level);
                         const bool isSmaller = packed.size() < data->size();
                         const quint32 crc = NCrc32::Update(0, data->data(), data->size());
                         NByteBuilder header;
                         header.AddLe(MAGIC_BLOCK);
                         header.AddU8(isSmaller ? METHOD_DEFLATE : METHOD_STORE);
                         header.AddU8(0);
                         header.AddLe(static_cast<quint32>(data->size()));
                         header.AddLe(static_cast<quint32>(isSmaller ? packed.size() : data->size()));
                         header.AddLe(crc);
                         header.AddLe(MAGIC_END);
                         input.GetMonitor().Advance(data->size());
                         return [chain, header = header.GetBytes(), bytes = isSmaller ? std::move(packed) : std::move(*data), &out]
                         {
                             out.Write(header);
                             if(chain->encryption)
                             {
                                 chain->encryption->Write(bytes, out);
                             }
                             else
                             {
                                 out.Write(bytes);
                             }
                         };
                     });
        }
        if(isEncrypted)
        {
            pool.AddStep([chain, &out]
                         {
                             out.WriteAt(chain->checksumPos, chain->encryption->GetChecksum());
                         });
        }
    }
    pool.Finish();

    NByteBuilder end;
    end.AddLe(MAGIC_END);
    out.Write(end.GetBytes());
}

}
