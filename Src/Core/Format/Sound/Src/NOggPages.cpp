#include "NOggPages.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_PIECE = 255; // bytes
constexpr size_t MAX_PIECE_COUNT = 255;
constexpr size_t PAGE_BYTES = 4096; // A page ends after about so many bytes.
constexpr quint32 STREAM_NUMBER = 1;

// The checksum with its highest bit first
[[nodiscard]] quint32 GetChecksum(std::span<const quint8> bytes)
{
    static const std::array<quint32, 256> TABLE = []
    {
        constexpr quint32 POLYNOMIAL = 0x04C11DB7;
        constexpr quint32 HIGHEST_BIT = 1U << 31;
        std::array<quint32, 256> table{};
        for(quint32 index = 0; index < table.size(); index++)
        {
            quint32 value = index << 24;
            for(int bit = 0; bit < 8; bit++)
            {
                value = (value & HIGHEST_BIT) != 0 ? value << 1 ^ POLYNOMIAL : value << 1;
            }
            table[index] = value;
        }
        return table;
    }();
    quint32 checksum = 0;
    for(const quint8 byte : bytes)
    {
        checksum = checksum << 8 ^ TABLE[checksum >> 24 ^ byte];
    }
    return checksum;
}

}

NOggPages::NOggPages(NByteSink& sink)
    : sink(&sink)
{
}

void NOggPages::Add(std::span<const quint8> packet, quint64 newPosition)
{
    if(this->bytes.size() >= PAGE_BYTES)
    {
        WritePage(false);
    }
    while(true)
    {
        if(this->sizes.size() == MAX_PIECE_COUNT)
        {
            WritePage(false);
        }
        const size_t size = std::min(packet.size(), MAX_PIECE);
        this->sizes.push_back(static_cast<quint8>(size));
        this->bytes.insert(this->bytes.end(), packet.begin(), packet.begin() + static_cast<ptrdiff_t>(size));
        packet = packet.subspan(size);
        if(size < MAX_PIECE)
        {
            break;
        }
    }
    this->position = newPosition;
}

void NOggPages::EndPage()
{
    if(!this->sizes.empty())
    {
        WritePage(false);
    }
}

void NOggPages::Finish(quint64 end)
{
    this->position = end;
    WritePage(true);
}

void NOggPages::WritePage(bool isLast)
{
    constexpr quint8 REST = 1;
    constexpr quint8 FIRST = 2;
    constexpr quint8 LAST = 4;
    constexpr qsizetype CHECKSUM_POS = 22;
    NByteBuilder page;
    page.AddBytes(QByteArrayLiteral("OggS"));
    page.AddLe(quint8{ 0 });
    page.AddLe(static_cast<quint8>((this->isInPacket ? REST : 0) | (this->number == 0 ? FIRST : 0) | (isLast ? LAST : 0)));
    page.AddLe(this->position);
    page.AddLe(STREAM_NUMBER);
    page.AddLe(this->number);
    page.AddLe(quint32{ 0 });
    page.AddLe(static_cast<quint8>(this->sizes.size()));
    page.AddBytes(this->sizes);
    page.AddBytes(this->bytes);
    std::vector<quint8> whole = page.GetBytes();
    qToLittleEndian(GetChecksum(whole), whole.data() + CHECKSUM_POS);
    this->sink->Write(whole);

    this->isInPacket = !this->sizes.empty() && this->sizes.back() == MAX_PIECE;
    this->sizes.clear();
    this->bytes.clear();
    this->position = NO_POSITION;
    this->number++;
}

}
