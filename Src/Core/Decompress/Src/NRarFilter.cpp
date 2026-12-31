#include "NRarFilter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NRarAudio.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_CHANNELS = 1024;

}

void NRarFilter::Apply(std::vector<quint8>& data) const
{
    switch(this->kind)
    {
    case NRarFilterKind::DELTA:
        ApplyDelta(data);
        break;
    case NRarFilterKind::X86:
    case NRarFilterKind::X86_WITH_JUMP:
        ApplyX86(data);
        break;
    case NRarFilterKind::ARM:
        ApplyArm(data);
        break;
    case NRarFilterKind::ITANIUM:
        ApplyItanium(data);
        break;
    case NRarFilterKind::RGB:
        ApplyRgb(data);
        break;
    case NRarFilterKind::AUDIO:
        ApplyAudio(data);
        break;
    }
}

void NRarFilter::ApplyDelta(std::vector<quint8>& data) const
{
    if(this->channels == 0 || this->channels > MAX_CHANNELS)
    {
        ThrowDamaged();
    }
    const std::vector<quint8> packed = data;
    size_t from = 0;
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        quint8 value = 0;
        for(size_t to = channel; to < data.size(); to += this->channels)
        {
            value = static_cast<quint8>(value - packed[from++]);
            data[to] = value;
        }
    }
}

void NRarFilter::ApplyX86(std::vector<quint8>& data) const
{
    constexpr quint32 ADDRESS_RANGE = 1U << 24;
    constexpr quint32 SIGN = 1U << 31;
    constexpr quint8 CALL = 0xE8;
    constexpr quint8 JUMP = 0xE9;
    const bool hasJump = this->kind == NRarFilterKind::X86_WITH_JUMP;
    size_t pos = 0;
    while(pos + 1 + sizeof(quint32) <= data.size())
    {
        const quint8 code = data[pos++];
        if(code != CALL && !(hasJump && code == JUMP))
        {
            continue;
        }
        const quint32 position = static_cast<quint32>(this->start + pos);
        const quint32 offset = this->hasAddressWrap ? position % ADDRESS_RANGE : position;
        const quint32 address = qFromLittleEndian<quint32>(data.data() + pos);
        if((address & SIGN) != 0)
        {
            if(((address + offset) & SIGN) == 0)
            {
                qToLittleEndian<quint32>(address + ADDRESS_RANGE, data.data() + pos);
            }
        }
        else if(address < ADDRESS_RANGE)
        {
            qToLittleEndian<quint32>(address - offset, data.data() + pos);
        }
        pos += sizeof(quint32);
    }
}

void NRarFilter::ApplyArm(std::vector<quint8>& data) const
{
    constexpr quint8 BRANCH_ALWAYS = 0xEB;
    constexpr quint32 ADDRESS_MASK = 0xFFFFFF;
    for(size_t pos = 0; pos + sizeof(quint32) <= data.size(); pos += sizeof(quint32))
    {
        if(data[pos + 3] == BRANCH_ALWAYS)
        {
            const quint32 code = qFromLittleEndian<quint32>(data.data() + pos);
            const quint32 address = (code - static_cast<quint32>((this->start + pos) / sizeof(quint32))) & ADDRESS_MASK;
            qToLittleEndian<quint32>((code & ~ADDRESS_MASK) | address, data.data() + pos);
        }
    }
}

void NRarFilter::ApplyItanium(std::vector<quint8>& data) const
{
    // A bundle has 5 bits that name its units, and three instructions of 41 bits.
    constexpr size_t BUNDLE_SIZE = 16;
    constexpr size_t MIN_LEFT = 21;
    constexpr std::array<quint8, 16> BRANCH_SLOTS{ 4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0 };
    constexpr quint64 BRANCH_CODE = 5;
    constexpr quint64 ADDRESS_MASK = 0xFFFFF;
    quint64 bundle = this->start / BUNDLE_SIZE;
    for(size_t pos = 0; pos + MIN_LEFT < data.size(); pos += BUNDLE_SIZE)
    {
        const int kindIndex = (data[pos] & 0x1F) - 0x10;
        const quint8 branchSlots = kindIndex >= 0 ? BRANCH_SLOTS[static_cast<size_t>(kindIndex)] : 0;
        for(unsigned slot = 0; slot < 3; slot++)
        {
            if((branchSlots & (1U << slot)) == 0)
            {
                continue;
            }
            const unsigned firstBit = slot * 41 + 5;
            const size_t bytePos = pos + firstBit / 8;
            const unsigned shift = firstBit % 8;
            quint64 code = qFromLittleEndian<quint64>(data.data() + bytePos);
            if(((code >> (shift + 37)) & 0xF) == BRANCH_CODE)
            {
                const unsigned addressShift = shift + 13;
                const quint64 address = (((code >> addressShift) & ADDRESS_MASK) - bundle) & ADDRESS_MASK;
                code = (code & ~(ADDRESS_MASK << addressShift)) | (address << addressShift);
                qToLittleEndian<quint64>(code, data.data() + bytePos);
            }
        }
        bundle++;
    }
}

void NRarFilter::ApplyRgb(std::vector<quint8>& data) const
{
    constexpr size_t COLORS = 3;
    if(this->rowSize < COLORS)
    {
        ThrowDamaged();
    }
    const std::vector<quint8> packed = data;
    size_t from = 0;
    for(size_t color = 0; color < COLORS; color++)
    {
        int left = 0;
        for(size_t to = color; to < data.size(); to += COLORS)
        {
            // Guess from the neighbors left, above, and diagonal, like the Paeth filter of PNG.
            int guess = left;
            if(to >= this->rowSize)
            {
                const int up = data[to - this->rowSize + COLORS];
                const int upLeft = data[to - this->rowSize];
                const int leftError = std::abs(up - upLeft);
                const int upError = std::abs(left - upLeft);
                const int upLeftError = std::abs(left + up - 2 * upLeft);
                if(leftError > upError || leftError > upLeftError)
                {
                    guess = upError <= upLeftError ? up : upLeft;
                }
            }
            data[to] = static_cast<quint8>(guess - packed[from++]);
            left = data[to];
        }
    }
    // Red and blue were stored as the difference to green.
    for(size_t pos = this->redPos; pos + 2 < data.size(); pos += COLORS)
    {
        data[pos] = static_cast<quint8>(data[pos] + data[pos + 1]);
        data[pos + 2] = static_cast<quint8>(data[pos + 2] + data[pos + 1]);
    }
}

void NRarFilter::ApplyAudio(std::vector<quint8>& data) const
{
    constexpr size_t ADAPT_INTERVAL = 32;
    if(this->channels == 0 || this->channels > MAX_CHANNELS)
    {
        ThrowDamaged();
    }
    const std::vector<quint8> packed = data;
    size_t from = 0;
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        NRarAudio<3> audio;
        size_t count = 0;
        for(size_t to = channel; to < data.size(); to += this->channels)
        {
            audio.Shift();
            data[to] = audio.Decode(packed[from++], { audio.history[0], audio.history[1], audio.history[2] });
            if(count % ADAPT_INTERVAL == 0)
            {
                audio.Adapt();
            }
            count++;
        }
    }
}

}
