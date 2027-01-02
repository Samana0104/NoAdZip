#include "NSnappyDecoder.h"

#include "NArchiveError.h"
#include "NCrc32c.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

NSnappyDecoder::NSnappyDecoder(NInputPtr input)
    : input(std::move(input))
{
}

std::vector<quint8> NSnappyDecoder::UnpackBlock(std::span<const quint8> packed, const size_t maxSize)
{
    size_t pos = 0;
    const auto read = [&packed, &pos](const size_t count)
    {
        size_t value = 0;
        if(count > packed.size() - pos)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < count; index++)
        {
            value |= size_t{ packed[pos++] } << (8 * index);
        }
        return value;
    };
    constexpr unsigned MAX_SHIFT = 28;
    size_t size = 0;
    size_t part = 0x80;
    for(unsigned shift = 0; (part & 0x80) != 0; shift += 7)
    {
        part = read(1);
        size |= (part & 0x7F) << shift;
        if(shift > MAX_SHIFT || size > maxSize)
        {
            ThrowDamaged();
        }
    }
    std::vector<quint8> out(size);
    size_t outPos = 0;
    while(pos < packed.size())
    {
        constexpr size_t LONG_LITERALS = 60;
        const size_t tag = read(1);
        const size_t kind = tag & 3;
        size_t length = (tag >> 2) + 1;
        size_t distance = 0;
        if(kind == 0)
        {
            length = length > LONG_LITERALS ? read(length - LONG_LITERALS) + 1 : length;
            if(length > packed.size() - pos || length > out.size() - outPos)
            {
                ThrowDamaged();
            }
            std::copy_n(packed.data() + pos, length, out.data() + outPos);
            pos += length;
            outPos += length;
            continue;
        }
        if(kind == 1)
        {
            constexpr size_t MIN_SHORT = 4;
            length = (tag >> 2 & 7) + MIN_SHORT;
            distance = (tag >> 5) << 8 | read(1);
        }
        else
        {
            distance = read(kind == 2 ? 2 : 4);
        }
        if(distance == 0 || distance > outPos || length > out.size() - outPos)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < length; index++)
        {
            out[outPos + index] = out[outPos + index - distance];
        }
        outPos += length;
    }
    if(outPos != out.size())
    {
        ThrowDamaged();
    }
    return out;
}

quint32 NSnappyDecoder::MaskCrc(const quint32 crc)
{
    constexpr quint32 DELTA = 0xA282EAD8;
    return std::rotr(crc, 15) + DELTA;
}

size_t NSnappyDecoder::Read(quint8* out, size_t size)
{
    constexpr quint8 PACKED = 0x00;
    constexpr quint8 STORED = 0x01;
    constexpr quint8 FIRST_SKIPPABLE = 0x80;
    constexpr size_t MAX_BLOCK = 65536;
    constexpr size_t MAX_PACKED = MAX_BLOCK * 2;
    while(this->readPos == this->data.size() && size > 0)
    {
        if(this->input->IsAtEnd())
        {
            return 0;
        }
        const quint32 head = this->input->ReadLe32();
        const quint8 kind = static_cast<quint8>(head);
        size_t blockSize = head >> 8;
        if(kind >= FIRST_SKIPPABLE)
        {
            this->input->Skip(blockSize);
            continue;
        }
        if(kind > STORED || blockSize < sizeof(quint32) || blockSize > MAX_PACKED)
        {
            ThrowDamaged();
        }
        const quint32 crc = this->input->ReadLe32();
        blockSize -= sizeof(crc);
        this->data.resize(blockSize);
        this->input->ReadExact(this->data.data(), blockSize);
        if(kind == PACKED)
        {
            this->data = UnpackBlock(this->data, MAX_BLOCK);
        }
        this->readPos = 0;
        if(!IS_FUZZING && MaskCrc(NCrc32c::Update(0, this->data.data(), this->data.size())) != crc)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    const size_t count = std::min(size, this->data.size() - this->readPos);
    std::copy_n(this->data.data() + this->readPos, count, out);
    this->readPos += count;
    return count;
}

}
