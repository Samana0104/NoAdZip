#include "NPgpPackets.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 IS_PACKET = 0x80;
constexpr quint8 IS_NEW = 0x40;

struct NLength
{
    quint64 size = 0;
    bool hasMore = false;
    bool isEndless = false;
};

constexpr quint64 MIN_FIRST_PART = 512;

// Only packets with data can be in parts.
[[nodiscard]] bool CanHaveParts(const NPgpKind kind)
{
    constexpr std::array KINDS{ NPgpKind::COMPRESSED, NPgpKind::ENCRYPTED, NPgpKind::LITERAL, NPgpKind::SIGNED_ENCRYPTED, NPgpKind::SEALED_ENCRYPTED };
    const bool canHaveParts = std::ranges::find(KINDS, kind) != KINDS.end();
    return canHaveParts;
}

// The length of a packet in the new form
template <typename TRead>
NLength ReadNewLength(const TRead& read)
{
    constexpr quint64 TWO_BYTES = 192;
    constexpr quint64 FIRST_PART = 224;
    constexpr quint64 FOUR_BYTES = 255;
    NLength length;
    const quint64 first = read(1);
    if(first < TWO_BYTES)
    {
        length.size = first;
    }
    else if(first < FIRST_PART)
    {
        length.size = ((first - TWO_BYTES) << 8) + read(1) + TWO_BYTES;
    }
    else if(first == FOUR_BYTES)
    {
        length.size = read(sizeof(quint32));
    }
    else
    {
        length.size = 1ULL << (first - FIRST_PART);
        length.hasMore = true;
    }
    return length;
}

template <typename TRead>
std::pair<NPgpKind, NLength> ReadHead(const TRead& read)
{
    constexpr quint8 NEW_MASK = 0x3F;
    constexpr quint8 OLD_MASK = 0xF;
    constexpr quint8 ENDLESS = 3;
    const quint8 head = static_cast<quint8>(read(1));
    if((head & IS_PACKET) == 0)
    {
        ThrowDamaged();
    }
    NLength length;
    quint8 kind = head & NEW_MASK;
    if((head & IS_NEW) != 0)
    {
        length = ReadNewLength(read);
    }
    else
    {
        kind = head >> 2 & OLD_MASK;
        const quint8 sizeKind = head & 3;
        length.isEndless = sizeKind == ENDLESS;
        length.size = length.isEndless ? 0 : read(size_t{ 1 } << sizeKind);
    }
    return { static_cast<NPgpKind>(kind), length };
}

}

NPgpPacket NPgpPackets::Next(const NFileReader& file, quint64& pos, const size_t maxParts)
{
    const auto read = [&file, &pos](const size_t size)
    {
        quint64 value = 0;
        for(const char byte : file.ReadBlock(pos, size))
        {
            value = value << 8 | static_cast<quint8>(byte);
        }
        pos += size;
        return value;
    };
    auto [kind, length] = ReadHead(read);
    NPgpPacket packet;
    packet.kind = kind;
    bool hasMore = true;
    while(hasMore)
    {
        const quint64 left = file.GetSize() - pos;
        const quint64 size = length.isEndless ? left : length.size;
        if(size > left)
        {
            ThrowDamaged();
        }
        if(length.hasMore && packet.body.empty() && (size < MIN_FIRST_PART || !CanHaveParts(kind)))
        {
            ThrowDamaged();
        }
        packet.body.push_back({ pos, size });
        pos += size;
        hasMore = length.hasMore && packet.body.size() < maxParts;
        length = hasMore ? ReadNewLength(read) : NLength{};
    }
    return packet;
}

NPgpPackets::NBody::NBody(NInputPtr input)
    : input(std::move(input))
{
    const auto read = [this](const size_t size)
    {
        quint64 value = 0;
        for(size_t index = 0; index < size; index++)
        {
            value = value << 8 | this->input->ReadU8();
        }
        return value;
    };
    const auto [packetKind, length] = ReadHead(read);
    this->kind = packetKind;
    this->left = length.size;
    this->isEndless = length.isEndless;
    this->hasMore = length.hasMore;
    this->hasParts = length.hasMore;
}

NPgpKind NPgpPackets::NBody::GetKind() const
{
    return this->kind;
}

std::optional<quint64> NPgpPackets::NBody::GetSize() const
{
    const std::optional<quint64> size = this->isEndless || this->hasParts ? std::nullopt : std::optional(this->left);
    return size;
}

size_t NPgpPackets::NBody::Read(quint8* out, const size_t size)
{
    while(this->left == 0 && this->hasMore)
    {
        const NLength length = ReadNewLength([this](const size_t count)
                                             {
                                                 quint64 value = 0;
                                                 for(size_t index = 0; index < count; index++)
                                                 {
                                                     value = value << 8 | this->input->ReadU8();
                                                 }
                                                 return value;
                                             });
        this->left = length.size;
        this->hasMore = length.hasMore;
    }
    const size_t wanted = this->isEndless ? size : static_cast<size_t>(std::min<quint64>(size, this->left));
    const size_t count = wanted > 0 ? this->input->ReadSome(out, wanted) : 0;
    if(!this->isEndless)
    {
        if(count == 0 && wanted > 0)
        {
            ThrowDamaged();
        }
        this->left -= count;
    }
    return count;
}

}
