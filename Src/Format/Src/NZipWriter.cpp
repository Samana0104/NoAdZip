#include "NZipWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NDeflateEncoder.h"
#include "NParallelEncoder.h"
#include "NSaltedSink.h"
#include "NTimeEncoder.h"
#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LOCAL_MAGIC = 0x04034B50;
constexpr quint32 CENTRAL_MAGIC = 0x02014B50;
constexpr quint32 END_MAGIC = 0x06054B50;
constexpr quint32 END_64_MAGIC = 0x06064B50;
constexpr quint32 END_64_LOCATOR_MAGIC = 0x07064B50;
constexpr quint16 VERSION_DEFLATE = 20;
constexpr quint16 VERSION_64 = 45;
constexpr quint16 VERSION_AES = 51;
constexpr quint16 MADE_BY_UNIX = 3 << 8; // the attributes hold a Unix mode
constexpr quint16 FLAG_ENCRYPTED = 0x0001;
constexpr quint16 FLAG_UTF8 = 0x0800;
constexpr quint16 METHOD_STORED = 0;
constexpr quint16 METHOD_DEFLATE = 8;
constexpr quint16 METHOD_AES = 99;
constexpr quint16 EXTRA_ZIP64 = 0x0001;
constexpr quint16 EXTRA_TIME = 0x5455;
constexpr quint16 EXTRA_AES = 0x9901;
constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint32 MODE_FILE = 0100644;
constexpr quint32 MODE_EXECUTABLE = 0100755;
constexpr quint32 MODE_DIRECTORY = 0040755;
constexpr quint32 MODE_LINK = 0120777;
constexpr quint32 MAX_32 = 0xFFFFFFFF;
constexpr quint16 MAX_16 = 0xFFFF;
constexpr quint64 LARGE_SIZE = 0xF0000000; // may need more than 32 bits after packing

// What the headers of a file say
struct NZipRecord
{
    const NPackItem* item = nullptr;
    QByteArray name;
    quint16 method = METHOD_STORED;
    bool isEncrypted = false;
    bool isLarge = false; // the local header has room for 64 bits
    quint32 crc = 0;
    quint64 size = 0;
    quint64 packedSize = 0;
    quint64 offset = 0;
};

// Counts and passes on.
class NCountingSink final : public NByteSink
{
public:
    explicit NCountingSink(NByteSink& sink)
        : sink(sink)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->sink.Write(data, size);
        this->count += size;
    }

    [[nodiscard]] quint64 GetCount() const
    {
        return this->count;
    }

private:
    NByteSink& sink;
    quint64 count = 0;
};

// Deflate that also calculates the checksum
class NZipEncoder final : public NBlockEncoder
{
public:
    explicit NZipEncoder(NPackLevel level)
        : deflate(level)
    {
    }

    [[nodiscard]] size_t GetBlockSize() const override
    {
        const size_t size = this->deflate.GetBlockSize();
        return size;
    }

    [[nodiscard]] size_t GetHistorySize() const override
    {
        const size_t size = this->deflate.GetHistorySize();
        return size;
    }

    void AddOriginal(std::span<const quint8> data) override
    {
        this->crc = NCrc32::Update(this->crc, data.data(), data.size());
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override
    {
        NOrderedPool::NStep step = this->deflate.Encode(data, historySize, isLast, sink);
        Advance(data.size() - historySize);
        return step;
    }

    [[nodiscard]] quint32 GetCrc() const
    {
        return this->crc;
    }

private:
    NDeflateEncoder deflate;
    quint32 crc = 0;
};

class NZipBuilder final
{
public:
    NZipBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
        , password(job.password.toUtf8())
        , records(static_cast<size_t>(job.items.size()))
        , pool(std::max(1U, std::thread::hardware_concurrency()))
    {
    }

    void Run()
    {
        for(size_t index = 0; index < this->records.size(); index++)
        {
            NZipRecord& record = this->records[index];
            record.item = &this->job.items.at(static_cast<qsizetype>(index));
            record.name = record.item->path.toUtf8() + (record.item->isDirectory ? "/" : "");
            record.size = NPackInput::GetSize(*record.item);
            record.isLarge = record.size >= LARGE_SIZE;
            record.isEncrypted = !this->password.isEmpty() && record.size > 0;
            if(record.name.size() > MAX_16)
            {
                ThrowUnsupported(record.item->path);
            }
            if(record.size <= NDeflateEncoder::BLOCK_SIZE)
            {
                AddSmall(record);
            }
            else
            {
                AddBig(record);
            }
        }
        this->pool.Finish();
        WriteDirectory();
    }

private:
    // One thread does everything for a small file.
    void AddSmall(NZipRecord& record)
    {
        this->pool.Add([this, &record]
                       {
                           std::vector<quint8> data(static_cast<size_t>(record.size));
                           if(!data.empty())
                           {
                               this->input.Open(*record.item)->ReadExact(data.data(), data.size());
                               record.crc = NCrc32::Update(0, data.data(), data.size());
                               std::vector<quint8> packed = NDeflateEncoder::Pack(data, 0, true, this->job.level);
                               this->input.GetMonitor().Advance(record.size);
                               if(packed.size() < data.size())
                               {
                                   data = std::move(packed);
                                   record.method = METHOD_DEFLATE;
                               }
                           }
                           if(record.isEncrypted)
                           {
                               NVectorSink encrypted;
                               NSaltedSink sink(encrypted, this->password);
                               sink.Write(data);
                               sink.Finish();
                               data = std::move(encrypted.GetBytes());
                           }
                           record.packedSize = data.size();
                           return [this, &record, data = std::move(data)]
                           {
                               record.offset = this->out.GetPos();
                               this->out.Write(MakeLocalHeader(record));
                               this->out.Write(data);
                           };
                       });
    }

    // Several threads work on one file. Its header is completed at the end.
    void AddBig(NZipRecord& record)
    {
        record.method = METHOD_DEFLATE;
        struct NChain
        {
            NChain(NByteSink& sink, NPackLevel level)
                : counter(sink)
                , encoder(level)
            {
            }

            NCountingSink counter;
            NZipEncoder encoder;
            std::optional<NSaltedSink> salted;
        };
        const auto chain = std::make_shared<NChain>(this->out, this->job.level);
        chain->encoder.SetMonitor(this->input.GetMonitor());
        this->pool.AddStep([this, &record]
                           {
                               record.offset = this->out.GetPos();
                               this->out.Write(MakeLocalHeader(record));
                           });
        if(record.isEncrypted)
        {
            // The salt is written at once, so this has to wait for the files before.
            this->pool.Finish();
            chain->salted.emplace(chain->counter, this->password);
        }
        NByteSink& target = record.isEncrypted ? static_cast<NByteSink&>(*chain->salted) : chain->counter;
        const NSourcePtr source = this->input.Open(*record.item);
        NParallelEncoder::Add(*source, chain->encoder, target, this->pool);
        this->pool.AddStep([this, &record, chain]
                           {
                               if(chain->salted)
                               {
                                   chain->salted->Finish();
                               }
                               record.crc = chain->encoder.GetCrc();
                               record.packedSize = chain->counter.GetCount();
                               this->out.WriteAt(record.offset, MakeLocalHeader(record));
                           });
    }

    // With encryption the checksum is left out, because it says something about the data.
    [[nodiscard]] static quint32 GetStoredCrc(const NZipRecord& record)
    {
        return record.isEncrypted ? 0 : record.crc;
    }

    // The fields that both headers of a file have in common, from the needed version to the checksum
    static void AddCommon(NByteBuilder& builder, const NZipRecord& record, bool is64)
    {
        const bool isAscii = std::all_of(record.name.begin(), record.name.end(), [](char letter)
                                         {
                                             return static_cast<quint8>(letter) < 0x80;
                                         });
        const quint32 time = NTimeEncoder::ToDos(record.item->modified);
        builder.AddLe(record.isEncrypted ? VERSION_AES : is64 ? VERSION_64
                                                              : VERSION_DEFLATE);
        builder.AddLe(static_cast<quint16>((record.isEncrypted ? FLAG_ENCRYPTED : 0) | (isAscii ? 0 : FLAG_UTF8)));
        builder.AddLe(record.isEncrypted ? METHOD_AES : record.method);
        builder.AddLe(static_cast<quint16>(time));
        builder.AddLe(static_cast<quint16>(time >> 16));
        builder.AddLe(GetStoredCrc(record));
    }

    static void AddCommonExtra(NByteBuilder& extra, const NZipRecord& record)
    {
        const qint64 modified = NTimeEncoder::ToUnix(record.item->modified);
        if(record.item->modified.isValid() && modified >= std::numeric_limits<qint32>::min() && modified <= std::numeric_limits<qint32>::max())
        {
            constexpr quint8 HAS_MODIFIED = 1;
            extra.AddLe(EXTRA_TIME);
            extra.AddLe(quint16{ 5 });
            extra.AddU8(HAS_MODIFIED);
            extra.AddLe(static_cast<quint32>(static_cast<qint32>(modified)));
        }
        if(record.isEncrypted)
        {
            constexpr quint16 AES_WITHOUT_CRC = 2;
            constexpr quint8 AES_256 = 3;
            extra.AddLe(EXTRA_AES);
            extra.AddLe(quint16{ 7 });
            extra.AddLe(AES_WITHOUT_CRC);
            extra.AddBytes(QByteArrayLiteral("AE"));
            extra.AddU8(AES_256);
            extra.AddLe(record.method);
        }
    }

    [[nodiscard]] static std::vector<quint8> MakeLocalHeader(const NZipRecord& record)
    {
        NByteBuilder extra;
        if(record.isLarge)
        {
            extra.AddLe(EXTRA_ZIP64);
            extra.AddLe(quint16{ 16 });
            extra.AddLe(record.size);
            extra.AddLe(record.packedSize);
        }
        AddCommonExtra(extra, record);

        NByteBuilder header;
        header.AddLe(LOCAL_MAGIC);
        AddCommon(header, record, record.isLarge);
        header.AddLe(record.isLarge ? MAX_32 : static_cast<quint32>(record.packedSize));
        header.AddLe(record.isLarge ? MAX_32 : static_cast<quint32>(record.size));
        header.AddLe(static_cast<quint16>(record.name.size()));
        header.AddLe(static_cast<quint16>(extra.GetBytes().size()));
        header.AddBytes(record.name);
        header.AddBytes(extra.GetBytes());
        return header.GetBytes();
    }

    [[nodiscard]] static std::vector<quint8> MakeCentralHeader(const NZipRecord& record)
    {
        // Only values that are too large go into the extra field.
        const bool isSize64 = record.size >= MAX_32;
        const bool isPacked64 = record.packedSize >= MAX_32;
        const bool isOffset64 = record.offset >= MAX_32;
        NByteBuilder extra;
        if(isSize64 || isPacked64 || isOffset64)
        {
            extra.AddLe(EXTRA_ZIP64);
            extra.AddLe(static_cast<quint16>(8 * (int{ isSize64 } + int{ isPacked64 } + int{ isOffset64 })));
            for(const auto& [is64, value] : { std::pair(isSize64, record.size), std::pair(isPacked64, record.packedSize), std::pair(isOffset64, record.offset) })
            {
                if(is64)
                {
                    extra.AddLe(value);
                }
            }
        }
        AddCommonExtra(extra, record);

        const NPackItem& item = *record.item;
        const quint32 mode = item.IsLink() ? MODE_LINK : item.isDirectory ? MODE_DIRECTORY
                                                     : item.isExecutable  ? MODE_EXECUTABLE
                                                                          : MODE_FILE;
        NByteBuilder header;
        header.AddLe(CENTRAL_MAGIC);
        header.AddLe(static_cast<quint16>(MADE_BY_UNIX | VERSION_64));
        AddCommon(header, record, record.isLarge || isSize64 || isPacked64 || isOffset64);
        header.AddLe(isPacked64 ? MAX_32 : static_cast<quint32>(record.packedSize));
        header.AddLe(isSize64 ? MAX_32 : static_cast<quint32>(record.size));
        header.AddLe(static_cast<quint16>(record.name.size()));
        header.AddLe(static_cast<quint16>(extra.GetBytes().size()));
        header.AddLe(quint16{ 0 }); // comment
        header.AddLe(quint16{ 0 }); // disk
        header.AddLe(quint16{ 0 }); // internal attributes
        header.AddLe((mode << 16) | (item.isDirectory ? ATTRIBUTE_DIRECTORY : 0));
        header.AddLe(isOffset64 ? MAX_32 : static_cast<quint32>(record.offset));
        header.AddBytes(record.name);
        header.AddBytes(extra.GetBytes());
        return header.GetBytes();
    }

    void WriteDirectory()
    {
        const quint64 start = this->out.GetPos();
        for(const NZipRecord& record : this->records)
        {
            this->out.Write(MakeCentralHeader(record));
        }
        const quint64 end = this->out.GetPos();
        const quint64 size = end - start;
        const quint64 count = this->records.size();
        const bool is64 = count >= MAX_16 || size >= MAX_32 || start >= MAX_32;

        NByteBuilder trailer;
        if(is64)
        {
            constexpr quint64 REST_SIZE = 44; // of this record, after this field
            trailer.AddLe(END_64_MAGIC);
            trailer.AddLe(REST_SIZE);
            trailer.AddLe(static_cast<quint16>(MADE_BY_UNIX | VERSION_64));
            trailer.AddLe(VERSION_64);
            trailer.AddLe(quint32{ 0 }); // this disk
            trailer.AddLe(quint32{ 0 }); // the disk with the directory
            trailer.AddLe(count);
            trailer.AddLe(count);
            trailer.AddLe(size);
            trailer.AddLe(start);
            trailer.AddLe(END_64_LOCATOR_MAGIC);
            trailer.AddLe(quint32{ 0 });
            trailer.AddLe(end);
            trailer.AddLe(quint32{ 1 }); // disks
        }
        trailer.AddLe(END_MAGIC);
        trailer.AddLe(quint32{ 0 }); // both disk numbers
        trailer.AddLe(is64 ? MAX_16 : static_cast<quint16>(count));
        trailer.AddLe(is64 ? MAX_16 : static_cast<quint16>(count));
        trailer.AddLe(is64 ? MAX_32 : static_cast<quint32>(size));
        trailer.AddLe(is64 ? MAX_32 : static_cast<quint32>(start));
        trailer.AddLe(quint16{ 0 }); // comment
        this->out.Write(trailer.GetBytes());
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    QByteArray password;
    std::vector<NZipRecord> records;
    NOrderedPool pool; // the last member, because its work uses the others
};

}

QStringList NZipWriter::GetSuffixes() const
{
    return { QStringLiteral("zip") };
}

bool NZipWriter::CanPackMany() const
{
    return true;
}

bool NZipWriter::CanEncrypt() const
{
    return true;
}

void NZipWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NZipBuilder(job, input, out).Run();
}

}
