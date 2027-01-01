#include "NOpusPacket.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 COUNT_MASK = 0x3F;
constexpr quint32 MAX_COUNT = 5760; // samples in a packet, which are 120 milliseconds

// How many frames a packet has
enum NKind : quint8
{
    ONE,
    TWO_EQUAL,
    TWO,
    MANY,
    KIND_MASK = 3
};

// Reads the bytes of a packet. Nothing is valid anymore after an error.
class NSizeReader final
{
public:
    explicit NSizeReader(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] quint8 ReadByte()
    {
        if(this->pos >= this->data.size())
        {
            this->isDamaged = true;
            return 0;
        }
        return this->data[this->pos++];
    }

    [[nodiscard]] size_t ReadSize()
    {
        constexpr size_t LARGE = 252;
        const size_t first = ReadByte();
        return first < LARGE ? first : first + size_t{ 4 } * ReadByte();
    }

    std::span<const quint8> data;
    size_t pos = 0;
    bool isDamaged = false;
};

}

void NOpusPacket::ReadHead(quint8 head)
{
    constexpr quint8 MUSIC_FLAG = 0x80;
    constexpr quint8 MIXED_BITS = 0x60;
    constexpr quint8 STEREO_FLAG = 0x04;
    constexpr quint32 SHORTEST = RATE / 400;
    constexpr quint32 SHORT = RATE / 100;
    constexpr std::array<size_t, 4> ENDS{ 13, 17, 19, 21 };
    constexpr std::array<quint32, 3> RATES{ 8000, 12000, 16000 };
    const unsigned size = head >> 3 & 3;
    const size_t width = head >> 5 & 3;
    this->channels = (head & STEREO_FLAG) != 0 ? 2 : 1;
    if((head & MUSIC_FLAG) != 0)
    {
        this->mode = NMode::MUSIC;
        this->end = ENDS[width];
        this->frameCount = SHORTEST << size;
    }
    else if((head & MIXED_BITS) == MIXED_BITS)
    {
        this->mode = NMode::MIXED;
        this->speechRate = RATES.back();
        this->end = (head >> 4 & 1) == 0 ? ENDS[2] : ENDS[3];
        this->frameCount = (size & 1) == 0 ? SHORT : SHORT * 2;
    }
    else
    {
        constexpr unsigned LONGEST = 3;
        constexpr quint32 LONGEST_PARTS = 6;
        this->mode = NMode::SPEECH;
        this->speechRate = RATES[width];
        this->end = ENDS[std::min<size_t>(width, 1)];
        this->frameCount = size == LONGEST ? SHORT * LONGEST_PARTS : SHORT << size;
    }
}

quint32 NOpusPacket::GetCount(quint8 head, quint8 next)
{
    NOpusPacket packet;
    packet.ReadHead(head);
    const quint8 kind = head & KIND_MASK;
    const quint32 many = next & COUNT_MASK;
    const quint32 count = packet.frameCount * (kind == ONE ? 1 : kind == MANY ? many
                                                                              : 2);
    return count > MAX_COUNT ? 0 : count;
}

std::optional<NOpusPacket> NOpusPacket::Read(std::span<const quint8> data, bool hasSize)
{
    constexpr quint8 PADDED_FLAG = 0x40;
    constexpr quint8 SIZES_FLAG = 0x80;
    NSizeReader reader(data);
    const quint8 head = reader.ReadByte();
    const quint8 kind = head & KIND_MASK;
    const quint8 flags = kind == MANY ? reader.ReadByte() : 0;
    NOpusPacket packet;
    packet.ReadHead(head);
    const quint32 count = GetCount(head, flags) / packet.frameCount;
    if(count == 0 || reader.isDamaged)
    {
        return std::nullopt;
    }
    size_t padding = 0;
    for(bool hasMore = (flags & PADDED_FLAG) != 0; hasMore;)
    {
        constexpr quint8 LARGE = 255;
        const quint8 part = reader.ReadByte();
        hasMore = part == LARGE;
        padding += hasMore ? LARGE - 1 : part;
    }

    std::vector<size_t> sizes(count);
    const bool hasSizes = kind == TWO || (flags & SIZES_FLAG) != 0;
    for(size_t index = 0; hasSizes && index + 1 < count; index++)
    {
        sizes[index] = reader.ReadSize();
    }
    if(hasSize)
    {
        sizes.back() = reader.ReadSize();
    }
    const size_t used = reader.pos + padding;
    if(reader.isDamaged || used > data.size())
    {
        return std::nullopt;
    }
    const size_t left = data.size() - used;
    if(!hasSizes)
    {
        const size_t size = hasSize ? sizes.back() : left / count;
        if(!hasSize && size * count != left)
        {
            return std::nullopt;
        }
        std::ranges::fill(sizes, size);
    }
    else if(!hasSize)
    {
        const size_t before = std::accumulate(sizes.begin(), sizes.end(), size_t{ 0 });
        if(before > left)
        {
            return std::nullopt;
        }
        sizes.back() = left - before;
    }

    size_t pos = reader.pos;
    for(const size_t size : sizes)
    {
        if(size > MAX_FRAME_SIZE || size > data.size() - padding - pos)
        {
            return std::nullopt;
        }
        packet.frames.push_back(data.subspan(pos, size));
        pos += size;
    }
    packet.size = pos + padding;
    return packet;
}

}
