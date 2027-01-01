#include "NVorbisSetup.h"

#include "NArchiveError.h"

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

}

std::shared_ptr<const NVorbisSetup> NVorbisSetup::Read(std::span<const quint8> head, std::span<const quint8> setup)
{
    const auto made = std::make_shared<NVorbisSetup>();
    Check(head.size() > MARK_SIZE && setup.size() > MARK_SIZE && setup.front() == SETUP_MARK);
    NVorbisBits headBits(head.subspan(MARK_SIZE));
    made->ReadHead(headBits);

    NVorbisBits bits(setup.subspan(MARK_SIZE));
    const size_t bookCount = bits.Read(8) + size_t{ 1 };
    for(size_t index = 0; index < bookCount; index++)
    {
        made->books.emplace_back(bits);
    }
    const size_t timeCount = bits.Read(6) + size_t{ 1 };
    for(size_t index = 0; index < timeCount; index++)
    {
        static_cast<void>(bits.Read(16)); // never used
    }
    const size_t floorCount = bits.Read(6) + size_t{ 1 };
    for(size_t index = 0; index < floorCount; index++)
    {
        made->floors.push_back(NVorbisFloor::Make(bits, made->books));
    }
    const size_t residueCount = bits.Read(6) + size_t{ 1 };
    for(size_t index = 0; index < residueCount; index++)
    {
        made->residues.push_back(made->ReadResidue(bits));
    }
    const size_t mappingCount = bits.Read(6) + size_t{ 1 };
    for(size_t index = 0; index < mappingCount; index++)
    {
        made->mappings.push_back(made->ReadMapping(bits));
    }
    const size_t modeCount = bits.Read(6) + size_t{ 1 };
    for(size_t index = 0; index < modeCount; index++)
    {
        NMode mode;
        mode.isLong = bits.ReadFlag();
        static_cast<void>(bits.Read(16)); // the kind of the window, and of the transform. There is only one of each.
        static_cast<void>(bits.Read(16));
        mode.mapping = bits.Read(8);
        Check(mode.mapping < made->mappings.size());
        made->modes.push_back(mode);
    }
    Check(!bits.IsPastEnd());
    return made;
}

void NVorbisSetup::ReadHead(NVorbisBits& bits)
{
    constexpr unsigned MIN_SIZE_BITS = 6;
    constexpr unsigned MAX_SIZE_BITS = 13;
    const quint32 version = bits.Read(32);
    this->channels = bits.Read(8);
    this->rate = bits.Read(32);
    for(size_t index = 0; index < 3; index++)
    {
        static_cast<void>(bits.Read(32)); // bit rates
    }
    const unsigned shortBits = bits.Read(4);
    const unsigned longBits = bits.Read(4);
    Check(version == 0 && this->channels > 0 && this->rate > 0 && shortBits >= MIN_SIZE_BITS && shortBits <= longBits && longBits <= MAX_SIZE_BITS);
    this->blockSizes = { size_t{ 1 } << shortBits, size_t{ 1 } << longBits };
}

NVorbisSetup::NResidue NVorbisSetup::ReadResidue(NVorbisBits& bits) const
{
    constexpr quint32 MAX_KIND = 2;
    NResidue residue;
    residue.kind = bits.Read(16);
    residue.start = bits.Read(24);
    residue.end = bits.Read(24);
    residue.partSize = bits.Read(24) + size_t{ 1 };
    residue.kinds.resize(bits.Read(6) + size_t{ 1 });
    residue.kindBook = bits.Read(8);
    Check(residue.kind <= MAX_KIND && residue.end >= residue.start && residue.kindBook < this->books.size() && this->books[residue.kindBook].GetSize() > 0);
    std::vector<quint32> flags;
    for(size_t index = 0; index < residue.kinds.size(); index++)
    {
        constexpr unsigned LOW_BITS = 3;
        const quint32 low = bits.Read(LOW_BITS);
        flags.push_back(low | (bits.ReadFlag() ? bits.Read(5) << LOW_BITS : 0));
    }
    for(size_t index = 0; index < residue.kinds.size(); index++)
    {
        for(size_t pass = 0; pass < NResidue::PASS_COUNT; pass++)
        {
            if((flags[index] >> pass & 1) != 0)
            {
                const size_t book = bits.Read(8);
                Check(book < this->books.size() && this->books[book].HasValues());
                residue.kinds[index].books[pass] = book;
            }
        }
    }
    return residue;
}

NVorbisSetup::NMapping NVorbisSetup::ReadMapping(NVorbisBits& bits) const
{
    NMapping mapping;
    Check(bits.Read(16) == 0);
    const size_t partCount = bits.ReadFlag() ? bits.Read(4) + size_t{ 1 } : 1;
    if(bits.ReadFlag())
    {
        const size_t pairCount = bits.Read(8) + size_t{ 1 };
        const unsigned channelBits = static_cast<unsigned>(std::bit_width(this->channels - 1));
        for(size_t index = 0; index < pairCount; index++)
        {
            const size_t size = bits.Read(channelBits);
            const size_t angle = bits.Read(channelBits);
            Check(size != angle && size < this->channels && angle < this->channels);
            mapping.pairs.emplace_back(size, angle);
        }
    }
    Check(bits.Read(2) == 0);
    mapping.channelParts.resize(this->channels);
    for(size_t channel = 0; channel < this->channels && partCount > 1; channel++)
    {
        mapping.channelParts[channel] = bits.Read(4);
        Check(mapping.channelParts[channel] < partCount);
    }
    for(size_t index = 0; index < partCount; index++)
    {
        static_cast<void>(bits.Read(8)); // never used
        NMapping::NPart part;
        part.floor = bits.Read(8);
        part.residue = bits.Read(8);
        Check(part.floor < this->floors.size() && part.residue < this->residues.size());
        mapping.parts.push_back(part);
    }
    return mapping;
}

std::optional<size_t> NVorbisSetup::GetBlockSize(quint8 start) const
{
    const size_t mode = start >> 1 & ((1U << GetModeBits()) - 1);
    if((start & 1) != 0 || mode >= this->modes.size())
    {
        return std::nullopt;
    }
    return this->blockSizes[this->modes[mode].isLong ? 1 : 0];
}

unsigned NVorbisSetup::GetModeBits() const
{
    return static_cast<unsigned>(std::bit_width(this->modes.size() - 1));
}

}
