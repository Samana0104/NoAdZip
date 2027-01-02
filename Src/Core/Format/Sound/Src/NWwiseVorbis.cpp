#include "NWwiseVorbis.h"

#include <QFile>
#include <QtEndian>

#include "NArchiveError.h"
#include "NLsbBitWriter.h"

namespace NoAdZip
{

namespace
{

void Check(bool isGood)
{
    if(!isGood)
    {
        ThrowDamaged();
    }
}

// The codes of all sounds. They are in a shorter form than the one of Vorbis.
[[nodiscard]] std::span<const quint8> FindBook(quint32 index)
{
    static const QByteArray DATA = []
    {
        QFile file(QStringLiteral(":/Res/Data/wwise.bin"));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }();
    constexpr size_t NUMBER_SIZE = sizeof(quint32);
    const auto* const bytes = reinterpret_cast<const quint8*>(DATA.constData());
    const size_t size = static_cast<size_t>(DATA.size());
    Check(size > NUMBER_SIZE);
    const size_t list = qFromLittleEndian<quint32>(bytes + size - NUMBER_SIZE); // where each book starts, and where the last one ends
    Check(list < size && index + size_t{ 1 } < (size - list) / NUMBER_SIZE);
    const size_t start = qFromLittleEndian<quint32>(bytes + list + index * NUMBER_SIZE);
    const size_t end = qFromLittleEndian<quint32>(bytes + list + (index + 1) * NUMBER_SIZE);
    Check(start <= end && end <= list);
    return { bytes + start, end - start };
}

// Copies numbers, and puts in what is missing.
class NSetupMaker final
{
public:
    NSetupMaker(std::span<const quint8> data, unsigned channels)
        : in(data)
        , channels(channels)
    {
        this->out.Write(NVorbisSetup::SETUP_MARK, 8);
        for(const char letter : std::string_view("vorbis"))
        {
            this->out.Write(static_cast<quint8>(letter), 8);
        }
    }

    [[nodiscard]] std::vector<quint8> Make()
    {
        const quint32 bookCount = Copy(8) + 1;
        for(quint32 index = 0; index < bookCount; index++)
        {
            constexpr unsigned INDEX_BITS = 10;
            NVorbisBits book(FindBook(this->in.Read(INDEX_BITS)));
            AddBook(book);
        }
        this->out.Write(0, 6); // the numbers that no file uses
        this->out.Write(0, 16);
        CopyAll([this]
                {
                    CopyFloor();
                });
        CopyAll([this]
                {
                    CopyResidue();
                });
        CopyAll([this]
                {
                    CopyMapping();
                });
        CopyAll([this]
                {
                    Copy(1);                // the size of the block
                    this->out.Write(0, 32); // the kind of the window, and of the transform
                    Copy(8);
                });
        Check(!this->in.IsPastEnd());
        this->out.Write(1, 1);
        this->out.Align();
        return std::move(this->out.GetBytes());
    }

private:
    quint32 Copy(unsigned count)
    {
        const quint32 value = this->in.Read(count);
        this->out.Write(value, count);
        return value;
    }

    template <typename NCopy>
    void CopyAll(const NCopy& copy)
    {
        const quint32 count = Copy(6) + 1;
        for(quint32 index = 0; index < count; index++)
        {
            copy();
        }
    }

    void AddBook(NVorbisBits& book)
    {
        constexpr quint32 BOOK_MARK = 0x564342;
        constexpr unsigned LENGTH_BITS = 5;
        const auto copy = [this, &book](unsigned count)
        {
            const quint32 value = book.Read(count);
            this->out.Write(value, count);
            return value;
        };
        const quint32 dimensions = book.Read(4);
        const quint32 entries = book.Read(14);
        this->out.Write(BOOK_MARK, 24);
        this->out.Write(dimensions, 16);
        this->out.Write(entries, 24);
        if(copy(1) != 0) // The codes are sorted by their length.
        {
            copy(LENGTH_BITS);
            for(quint32 index = 0; index < entries;)
            {
                index += copy(static_cast<unsigned>(std::bit_width(entries - index)));
                Check(index <= entries && !book.IsPastEnd());
            }
        }
        else
        {
            const quint32 bits = book.Read(3);
            Check(bits <= LENGTH_BITS);
            const bool hasGaps = copy(1) != 0;
            for(quint32 index = 0; index < entries; index++)
            {
                if(!hasGaps || copy(1) != 0)
                {
                    this->out.Write(book.Read(bits), LENGTH_BITS);
                }
            }
        }
        const quint32 kind = book.Read(1);
        this->out.Write(kind, 4);
        if(kind != 0)
        {
            copy(32); // the lowest value, and the step
            copy(32);
            const unsigned valueBits = copy(4) + 1;
            copy(1);
            const quint32 count = CountValues(entries, dimensions);
            for(quint32 index = 0; index < count; index++)
            {
                copy(valueBits);
            }
        }
        Check(!book.IsPastEnd());
    }

    // The largest number whose power is not above entries
    [[nodiscard]] static quint32 CountValues(quint32 entries, quint32 dimensions)
    {
        Check(dimensions > 0);
        const auto isSmall = [entries, dimensions](quint32 value)
        {
            quint64 power = 1;
            for(quint32 index = 0; index < dimensions && power <= entries; index++)
            {
                power *= value;
            }
            return power <= entries;
        };
        quint32 count = 0;
        while(isSmall(count + 1))
        {
            count++;
        }
        return count;
    }

    void CopyFloor()
    {
        this->out.Write(1, 16); // the kind of the floor
        std::vector<quint32> parts(Copy(5));
        for(quint32& part : parts)
        {
            part = Copy(4);
        }
        std::vector<quint32> sizes(parts.empty() ? 0 : *std::ranges::max_element(parts) + size_t{ 1 });
        for(quint32& size : sizes)
        {
            size = Copy(3) + 1;
            const quint32 bookBits = Copy(2);
            if(bookBits != 0)
            {
                Copy(8);
            }
            for(quint32 index = 0; index < 1U << bookBits; index++)
            {
                Copy(8);
            }
        }
        Copy(2);
        const quint32 pointBits = Copy(4);
        for(const quint32 part : parts)
        {
            for(quint32 index = 0; index < sizes[part]; index++)
            {
                Copy(pointBits);
            }
        }
    }

    void CopyResidue()
    {
        this->out.Write(this->in.Read(2), 16);
        Copy(24);
        Copy(24);
        Copy(24);
        std::vector<int> bookCounts(Copy(6) + size_t{ 1 });
        Copy(8);
        for(int& count : bookCounts)
        {
            count = std::popcount(Copy(3));
            count += Copy(1) != 0 ? std::popcount(Copy(5)) : 0;
        }
        for(int index = std::accumulate(bookCounts.begin(), bookCounts.end(), 0); index > 0; index--)
        {
            Copy(8);
        }
    }

    void CopyMapping()
    {
        this->out.Write(0, 16); // the kind of the mapping
        const quint32 partCount = Copy(1) != 0 ? Copy(4) + 1 : 1;
        if(Copy(1) != 0)
        {
            const unsigned channelBits = static_cast<unsigned>(std::bit_width(this->channels - 1));
            for(quint32 count = Copy(8) + 1; count > 0; count--)
            {
                Copy(channelBits);
                Copy(channelBits);
            }
        }
        Copy(2);
        for(unsigned channel = 0; channel < this->channels && partCount > 1; channel++)
        {
            Copy(4);
        }
        for(quint32 index = 0; index < partCount; index++)
        {
            Copy(8);
            Copy(8);
            Copy(8);
        }
    }

    NVorbisBits in;
    NLsbBitWriter out;
    unsigned channels;
};

}

NWwiseVorbis::NWwiseVorbis(const NOptions& options, std::span<const quint8> setup)
    : options(options)
{
    Check(options.head.channels > 0);
    this->heads = { NVorbisHeads::MakeHead(options.head), NVorbisHeads::MakeTexts(), NSetupMaker(setup, options.head.channels).Make() };
    this->setup = NVorbisSetup::Read(this->heads.front(), this->heads.back());
}

const std::vector<std::vector<quint8>>& NWwiseVorbis::GetHeads() const
{
    return this->heads;
}

const std::shared_ptr<const NVorbisSetup>& NWwiseVorbis::GetSetup() const
{
    return this->setup;
}

bool NWwiseVorbis::IsLong(quint8 start) const
{
    const size_t mode = start >> (this->options.isCut ? 0 : 1) & ((1U << this->setup->GetModeBits()) - 1);
    return mode < this->setup->modes.size() && this->setup->modes[mode].isLong;
}

size_t NWwiseVorbis::GetBlockSize(quint8 start) const
{
    return this->setup->blockSizes[IsLong(start) ? 1 : 0];
}

std::vector<quint8> NWwiseVorbis::MakePacket(std::span<const quint8> packet, bool isLastLong, bool isNextLong) const
{
    std::vector<quint8> made(packet.begin(), packet.end());
    if(!this->options.isCut || packet.empty())
    {
        return made;
    }
    // A bit for the kind of the packet, the mode, and two bits for the blocks next to a long one
    NLsbBitWriter out;
    const unsigned modeBits = this->setup->GetModeBits();
    const unsigned left = 8 - modeBits;
    out.Write((packet.front() & ((1U << modeBits) - 1)) << 1, modeBits + 1);
    if(IsLong(packet.front()))
    {
        out.Write((isLastLong ? 1 : 0) | (isNextLong ? 2 : 0), 2);
    }
    out.Write(static_cast<quint32>(packet.front() >> modeBits), left);
    for(const quint8 byte : packet.subspan(1))
    {
        out.Write(byte, 8);
    }
    out.Align();
    made = std::move(out.GetBytes());
    return made;
}

}
