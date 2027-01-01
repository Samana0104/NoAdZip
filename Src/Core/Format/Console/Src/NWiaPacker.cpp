#include "NWiaPacker.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDiscPadding.h"
#include "NLzmaPacker.h"
#include "NPackField.h"
#include "NParallelEncoder.h"
#include "NZstdEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t RVZ_CHUNK_SIZE = 128 * 1024;
constexpr size_t WIA_CHUNK_SIZE = 2 * 1024 * 1024; // the smallest one for WIA
constexpr size_t SECTOR_SIZE = 0x8000;             // The padding has another seed in each sector.
constexpr quint64 FIRST_DATA = 0x80;               // The bytes before are in the header.
constexpr quint32 METHOD_LZMA = 3;
constexpr quint32 METHOD_ZSTD = 5;
constexpr quint32 GAMECUBE = 1;

using NBytes = std::vector<quint8>;

// Writes the parts of a chunk, either as they are or as a seed.
class NPaddingFinder final
{
public:
    // Returns nothing if there is no padding.
    [[nodiscard]] static NBytes Pack(std::span<const quint8> chunk)
    {
        NByteBuilder out;
        size_t done = 0;
        for(size_t start = 0; start < chunk.size(); start += SECTOR_SIZE)
        {
            const NPart part = Find(chunk.subspan(start, std::min(SECTOR_SIZE, chunk.size() - start)));
            if(part.end == part.start)
            {
                continue;
            }
            AddPlain(out, chunk.subspan(done, start + part.start - done));
            constexpr quint32 IS_PADDING = 0x80000000;
            out.AddBe(static_cast<quint32>(part.end - part.start) | IS_PADDING);
            for(const quint32 number : part.seed)
            {
                out.AddBe(number);
            }
            done = start + part.end;
        }
        if(done > 0)
        {
            AddPlain(out, chunk.subspan(done));
        }
        return out.GetBytes();
    }

private:
    struct NPart
    {
        NDiscPadding::NSeed seed{};
        size_t start = 0;
        size_t end = 0;
    };

    static void AddPlain(NByteBuilder& out, std::span<const quint8> data)
    {
        if(!data.empty())
        {
            out.AddBe(static_cast<quint32>(data.size()));
            out.AddBytes(data);
        }
    }

    // shortcut: looks at the end and at the start of a sector, padding between two small files stays as it is
    [[nodiscard]] static NPart Find(std::span<const quint8> sector)
    {
        constexpr size_t SAMPLE_SIZE = NDiscPadding::STATE_SIZE;
        NPart part;
        if(sector.size() < SAMPLE_SIZE)
        {
            return part;
        }
        const size_t lastStart = (sector.size() - SAMPLE_SIZE) / sizeof(quint32) * sizeof(quint32);
        for(const size_t position : { lastStart, size_t{ 0 } })
        {
            const auto sample = sector.subspan(position).first<SAMPLE_SIZE>();
            const bool isEmpty = std::ranges::count(sample, 0) == static_cast<ptrdiff_t>(SAMPLE_SIZE);
            const std::optional<NDiscPadding::NSeed> seed = isEmpty ? std::nullopt : NDiscPadding::FindSeed(sample, position);
            if(seed)
            {
                NBytes made(sector.size());
                NDiscPadding(*seed).Read(made);
                part.seed = *seed;
                part.start = position;
                part.end = position + SAMPLE_SIZE;
                while(part.start > 0 && made[part.start - 1] == sector[part.start - 1])
                {
                    part.start--;
                }
                while(part.end < sector.size() && made[part.end] == sector[part.end])
                {
                    part.end++;
                }
                break;
            }
        }
        return part;
    }
};

class NWiaEncoder final : public NBlockEncoder
{
public:
    NWiaEncoder(bool isRvz, NPackLevel level, NFileWriter& out)
        : isRvz(isRvz)
        , level(level)
        , out(out)
        , settings(NLzmaPacker::GetSettings(level))
    {
        this->settings.dictionarySize = static_cast<quint32>(GetBlockSize());
    }

    [[nodiscard]] size_t GetBlockSize() const override
    {
        return this->isRvz ? RVZ_CHUNK_SIZE : WIA_CHUNK_SIZE;
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, [[maybe_unused]] NByteSink& sink) override
    {
        const bool isEmpty = std::ranges::all_of(data, [](quint8 value)
                                                 {
                                                     return value == 0;
                                                 });
        NBytes parts;
        NBytes packed;
        if(!isEmpty)
        {
            parts = this->isRvz ? NPaddingFinder::Pack(data) : NBytes();
            packed = Pack(parts.empty() ? data : std::span<const quint8>(parts));
        }
        return [this, data, isEmpty, parts = std::move(parts), packed = std::move(packed)]
        {
            const std::span<const quint8> plain = parts.empty() ? data : std::span<const quint8>(parts);
            const bool isPacked = !this->isRvz || packed.size() < plain.size();
            const quint32 size = isEmpty ? 0 : static_cast<quint32>(isPacked ? packed.size() : plain.size());
            this->groups.AddBe(isEmpty ? 0 : ToPlace(this->out.GetPos()));
            this->groups.AddBe(size | (this->isRvz && isPacked && !isEmpty ? IS_PACKED : 0));
            if(this->isRvz)
            {
                this->groups.AddBe(static_cast<quint32>(parts.size()));
            }
            this->groupCount++;
            if(!isEmpty)
            {
                this->out.Write(isPacked ? std::span<const quint8>(packed) : plain);
                Align(this->out);
            }
        };
    }

    [[nodiscard]] NBytes Pack(std::span<const quint8> data) const
    {
        NBytes packed;
        if(this->isRvz)
        {
            NZstdEncoder encoder(this->level);
            packed = NParallelEncoder::Pack(data, encoder);
        }
        else
        {
            packed = NLzmaPacker(data, this->settings).PackLzma();
        }
        return packed;
    }

    [[nodiscard]] const NBytes& GetGroups() const
    {
        return this->groups.GetBytes();
    }

    [[nodiscard]] quint32 GetGroupCount() const
    {
        return this->groupCount;
    }

    // What the decoder has to know about the method
    [[nodiscard]] NBytes GetProps() const
    {
        NByteBuilder props;
        if(!this->isRvz)
        {
            props.AddU8(this->settings.props.ToByte());
            props.AddLe(this->settings.dictionarySize);
        }
        return props.GetBytes();
    }

    // Parts of the file start at multiples of 4.
    static void Align(NFileWriter& out)
    {
        constexpr quint64 ALIGNMENT = sizeof(quint32);
        out.Write(NBytes(static_cast<size_t>((0 - out.GetPos()) % ALIGNMENT)));
    }

private:
    static constexpr quint32 IS_PACKED = 0x80000000;

    [[nodiscard]] static quint32 ToPlace(quint64 position)
    {
        const quint32 place = NPackField::Fit<quint32>(position / sizeof(quint32));
        return place;
    }

    bool isRvz;
    NPackLevel level;
    NFileWriter& out;
    NLzmaPacker::NSettings settings;
    NByteBuilder groups;
    quint32 groupCount = 0;
};

// Keeps the start of the disc, which the header repeats.
class NStartSource final : public NByteSource
{
public:
    explicit NStartSource(NByteSource& source)
        : source(source)
        , start(FIRST_DATA)
    {
        this->source.ReadExact(this->start.data(), this->start.size());
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = std::min(size, this->start.size() - this->position);
        if(count > 0)
        {
            std::copy_n(this->start.data() + this->position, count, out);
            this->position += count;
        }
        else
        {
            count = this->source.Read(out, size);
        }
        return count;
    }

    [[nodiscard]] const NBytes& GetStart() const
    {
        return this->start;
    }

private:
    NByteSource& source;
    NBytes start;
    size_t position = 0;
};

[[nodiscard]] QByteArray Hash(std::span<const quint8> data)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha1);
    return hash;
}

}

void NWiaPacker::Write(NByteSource& disc, quint64 size, bool isRvz, NPackLevel level, NFileWriter& out)
{
    constexpr size_t HEADER_SIZE = 0x48;
    constexpr size_t DISC_SIZE = 0xDC;
    constexpr size_t WII_MAGIC_POS = 0x18;
    constexpr quint32 WII_MAGIC = 0x5D1C9EA3;
    constexpr quint32 VERSION = 0x01000000;
    constexpr quint32 LEVEL = 5; // only for the user
    constexpr quint32 PARTITION_SIZE = 0x30;
    constexpr size_t PROPS_SIZE = 7;
    if(size < FIRST_DATA)
    {
        ThrowUnsupported(QStringLiteral("GCM"));
    }
    NStartSource source(disc);
    if(qFromBigEndian<quint32>(source.GetStart().data() + WII_MAGIC_POS) == WII_MAGIC)
    {
        ThrowUnsupported(QStringLiteral("Wii encryption")); // Encrypted data does not get smaller.
    }
    out.Write(NBytes(HEADER_SIZE + DISC_SIZE));
    NWiaEncoder encoder(isRvz, level, out);
    NParallelEncoder::Run(source, encoder, out);

    NByteBuilder region;
    region.AddBe(FIRST_DATA);
    region.AddBe(size - FIRST_DATA);
    region.AddBe(quint32{ 0 });
    region.AddBe(encoder.GetGroupCount());
    const auto writeTable = [&](const NBytes& table)
    {
        const NBytes packed = encoder.Pack(table);
        const std::pair place(out.GetPos(), static_cast<quint32>(packed.size()));
        out.Write(packed);
        NWiaEncoder::Align(out);
        return place;
    };
    const auto [regionPlace, regionSize] = writeTable(region.GetBytes());
    const auto [groupPlace, groupSize] = writeTable(encoder.GetGroups());

    NByteBuilder info;
    info.AddBe(GAMECUBE);
    info.AddBe(isRvz ? METHOD_ZSTD : METHOD_LZMA);
    info.AddBe(LEVEL);
    info.AddBe(static_cast<quint32>(encoder.GetBlockSize()));
    info.AddBytes(source.GetStart());
    info.AddBe(quint32{ 0 }); // partitions, which only the Wii has
    info.AddBe(PARTITION_SIZE);
    info.AddBe(quint64{ 0 });
    info.AddBytes(Hash({}));
    info.AddBe(quint32{ 1 });
    info.AddBe(regionPlace);
    info.AddBe(regionSize);
    info.AddBe(encoder.GetGroupCount());
    info.AddBe(groupPlace);
    info.AddBe(groupSize);
    NBytes props = encoder.GetProps();
    info.AddU8(static_cast<quint8>(props.size()));
    props.resize(PROPS_SIZE);
    info.AddBytes(props);

    // The oldest version of the readers that understand this
    constexpr quint32 RVZ_COMPATIBLE = 0x00030000;
    constexpr quint32 WIA_COMPATIBLE = 0x00080000;
    NByteBuilder header;
    header.AddBytes(isRvz ? QByteArrayLiteral("RVZ\x01") : QByteArrayLiteral("WIA\x01"));
    header.AddBe(VERSION);
    header.AddBe(isRvz ? RVZ_COMPATIBLE : WIA_COMPATIBLE);
    header.AddBe(static_cast<quint32>(DISC_SIZE));
    header.AddBytes(Hash(info.GetBytes()));
    header.AddBe(size);
    header.AddBe(out.GetPos());
    header.AddBytes(Hash(header.GetBytes()));
    header.AddBytes(info.GetBytes());
    out.WriteAt(0, header.GetBytes());
}

}
