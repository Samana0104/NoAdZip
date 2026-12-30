#include "NBranchDecoder.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr size_t BUFFER_SIZE = 64 * 1024;

quint32 ReadLe(const quint8* data)
{
    const quint32 value = qFromLittleEndian<quint32>(data);
    return value;
}

quint32 ReadBe(const quint8* data)
{
    const quint32 value = qFromBigEndian<quint32>(data);
    return value;
}

void WriteLe(quint32 value, quint8* data)
{
    qToLittleEndian(value, data);
}

void WriteBe(quint32 value, quint8* data)
{
    qToBigEndian(value, data);
}

size_t ConvertArm(quint8* data, size_t size, quint32 position)
{
    size_t index = 0;
    for(; index + 4 <= size; index += 4)
    {
        const quint32 code = ReadLe(data + index);
        if((code >> 24) == 0xEB) // BL
        {
            const quint32 address = (code << 2) - (position + static_cast<quint32>(index) + 8);
            WriteLe((code & 0xFF000000) | ((address >> 2) & 0x00FFFFFF), data + index);
        }
    }
    return index;
}

size_t ConvertArmThumb(quint8* data, size_t size, quint32 position)
{
    size_t index = 0;
    for(; index + 4 <= size; index += 2)
    {
        const quint32 high = qFromLittleEndian<quint16>(data + index);
        const quint32 low = qFromLittleEndian<quint16>(data + index + 2);
        if((high & 0xF800) == 0xF000 && (low & 0xF800) == 0xF800) // BL, two halves
        {
            quint32 address = (((high & 0x7FF) << 11) | (low & 0x7FF)) << 1;
            address = (address - (position + static_cast<quint32>(index) + 4)) >> 1;
            qToLittleEndian(static_cast<quint16>(0xF000 | ((address >> 11) & 0x7FF)), data + index);
            qToLittleEndian(static_cast<quint16>(0xF800 | (address & 0x7FF)), data + index + 2);
            index += 2;
        }
    }
    return index;
}

size_t ConvertArm64(quint8* data, size_t size, quint32 position)
{
    size_t index = 0;
    for(; index + 4 <= size; index += 4)
    {
        const quint32 current = position + static_cast<quint32>(index);
        quint32 code = ReadLe(data + index);
        if((code >> 26) == 0x25) // BL
        {
            WriteLe(0x94000000 | ((code - (current >> 2)) & 0x03FFFFFF), data + index);
        }
        else if((code & 0x9F000000) == 0x90000000) // ADRP
        {
            const quint32 page = ((code >> 29) & 3) | ((code >> 3) & 0x001FFFFC);
            if(((page + 0x00020000) & 0x001C0000) == 0)
            {
                const quint32 relative = page - (current >> 12);
                code &= 0x9000001F;
                code |= (relative & 3) << 29;
                code |= (relative & 0x0003FFFC) << 3;
                code |= (0U - (relative & 0x00020000)) & 0x00E00000;
                WriteLe(code, data + index);
            }
        }
    }
    return index;
}

size_t ConvertPowerPc(quint8* data, size_t size, quint32 position)
{
    size_t index = 0;
    for(; index + 4 <= size; index += 4)
    {
        const quint32 code = ReadBe(data + index);
        if((code & 0xFC000003) == 0x48000001) // BL
        {
            const quint32 address = (code & 0x03FFFFFC) - (position + static_cast<quint32>(index));
            WriteBe(0x48000001 | (address & 0x03FFFFFC), data + index);
        }
    }
    return index;
}

size_t ConvertSparc(quint8* data, size_t size, quint32 position)
{
    size_t index = 0;
    for(; index + 4 <= size; index += 4)
    {
        const quint32 code = ReadBe(data + index);
        const quint32 opcode = code >> 22;
        if(opcode == 0x100 || opcode == 0x1FF) // CALL to an address that is not far
        {
            const quint32 address = ((code << 2) - (position + static_cast<quint32>(index))) >> 2;
            const quint32 sign = (0U - ((address >> 22) & 1)) << 22;
            WriteBe((sign & 0x3FFFFFFF) | (address & 0x003FFFFF) | 0x40000000, data + index);
        }
    }
    return index;
}

size_t ConvertIa64(quint8* data, size_t size, quint32 position)
{
    constexpr size_t BUNDLE_SIZE = 16;
    constexpr size_t FIELD_SIZE = 6;
    // For each bundle type, a bit mask of the slots that can hold a branch
    constexpr std::array<quint8, 32> BRANCH_SLOTS{
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0
    };

    size_t index = 0;
    for(; index + BUNDLE_SIZE <= size; index += BUNDLE_SIZE)
    {
        const quint32 branchSlots = BRANCH_SLOTS[data[index] & 0x1F];
        for(size_t slot = 0; slot < 3; slot++)
        {
            if(((branchSlots >> slot) & 1) == 0)
            {
                continue;
            }
            const size_t bitPos = 5 + slot * 41;
            quint8* field = data + index + bitPos / 8;
            const unsigned shift = bitPos % 8;
            quint64 packed = 0;
            for(size_t byte = 0; byte < FIELD_SIZE; byte++)
            {
                packed |= static_cast<quint64>(field[byte]) << (8 * byte);
            }
            quint64 code = packed >> shift;
            if(((code >> 37) & 0xF) != 5 || ((code >> 9) & 7) != 0)
            {
                continue;
            }
            quint32 address = static_cast<quint32>((code >> 13) & 0xFFFFF) | (static_cast<quint32>((code >> 36) & 1) << 20);
            address = ((address << 4) - (position + static_cast<quint32>(index))) >> 4;
            code &= ~(0x8FFFFFULL << 13);
            code |= static_cast<quint64>(address & 0xFFFFF) << 13;
            code |= static_cast<quint64>(address & 0x100000) << 16;
            packed = (packed & ((1ULL << shift) - 1)) | (code << shift);
            for(size_t byte = 0; byte < FIELD_SIZE; byte++)
            {
                field[byte] = static_cast<quint8>(packed >> (8 * byte));
            }
        }
    }
    return index;
}

size_t ConvertRiscv(quint8* data, size_t size, quint32 position)
{
    constexpr size_t LONGEST = 8; // a pair of instructions
    size_t index = 0;
    for(; index + LONGEST <= size; index += 2)
    {
        const quint32 current = position + static_cast<quint32>(index);
        quint8* code = data + index;
        if(code[0] == 0xEF) // JAL
        {
            const quint32 first = code[1];
            if((first & 0x0D) != 0)
            {
                continue;
            }
            const quint32 address = (((first & 0xF0) << 13) | (quint32{ code[2] } << 9) | (quint32{ code[3] } << 1)) - current;
            code[1] = static_cast<quint8>((first & 0x0F) | ((address >> 8) & 0xF0));
            code[2] = static_cast<quint8>(((address >> 16) & 0x0F) | ((address >> 7) & 0x10) | ((address << 4) & 0xE0));
            code[3] = static_cast<quint8>(((address >> 4) & 0x7F) | ((address >> 13) & 0x80));
            index += 4 - 2;
        }
        else if((code[0] & 0x7F) == 0x17) // AUIPC
        {
            quint32 upper = ReadLe(code);
            quint32 lower = 0;
            if(upper & 0xE80)
            {
                // Not converted by the encoder, or a pair that only looks converted
                lower = ReadLe(code + 4);
                if((((upper << 8) ^ (lower - 3)) & 0xF8003) != 0)
                {
                    index += 6 - 2;
                    continue;
                }
                const quint32 address = (upper & 0xFFFFF000) + (lower >> 20);
                upper = 0x17 | (2 << 7) | (lower << 12);
                lower = address;
            }
            else
            {
                const quint32 baseRegister = upper >> 27;
                if(((upper - 0x3117) << 18) >= (baseRegister & 0x1D))
                {
                    index += 4 - 2;
                    continue;
                }
                const quint32 address = ReadBe(code + 4) - current;
                lower = (upper >> 12) | (address << 20);
                upper = 0x17 | (baseRegister << 7) | ((address + 0x800) & 0xFFFFF000);
            }
            WriteLe(upper, code);
            WriteLe(lower, code + 4);
            index += LONGEST - 2;
        }
    }
    return index;
}

}

NBranchDecoder::NBranchDecoder(NSourcePtr source, NBranchKind kind, quint32 startOffset)
    : source(std::move(source))
    , kind(kind)
    , position(startOffset)
    , buffer(BUFFER_SIZE)
    , x86(startOffset)
{
}

size_t NBranchDecoder::Read(quint8* out, size_t size)
{
    if(this->readPos == this->convertedEnd)
    {
        const size_t leftSize = this->dataEnd - this->convertedEnd;
        std::memmove(this->buffer.data(), this->buffer.data() + this->convertedEnd, leftSize);
        this->position += static_cast<quint32>(this->convertedEnd);
        const size_t count = this->source->ReadFully(this->buffer.data() + leftSize, BUFFER_SIZE - leftSize);
        this->dataEnd = leftSize + count;
        this->readPos = 0;
        // The last few bytes are too short for an instruction, so they were not converted.
        this->convertedEnd = this->dataEnd < BUFFER_SIZE ? this->dataEnd : 0;
        const size_t converted = Convert(this->buffer.data(), this->dataEnd);
        this->convertedEnd = std::max(this->convertedEnd, converted);
    }
    const size_t count = std::min(size, this->convertedEnd - this->readPos);
    std::memcpy(out, this->buffer.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

size_t NBranchDecoder::Convert(quint8* data, size_t size)
{
    size_t converted = 0;
    switch(this->kind)
    {
    case NBranchKind::X86:
        converted = this->x86.Convert(data, size);
        break;
    case NBranchKind::ARM:
        converted = ConvertArm(data, size, this->position);
        break;
    case NBranchKind::ARM_THUMB:
        converted = ConvertArmThumb(data, size, this->position);
        break;
    case NBranchKind::ARM64:
        converted = ConvertArm64(data, size, this->position);
        break;
    case NBranchKind::POWERPC:
        converted = ConvertPowerPc(data, size, this->position);
        break;
    case NBranchKind::SPARC:
        converted = ConvertSparc(data, size, this->position);
        break;
    case NBranchKind::IA64:
        converted = ConvertIa64(data, size, this->position);
        break;
    case NBranchKind::RISCV:
        converted = ConvertRiscv(data, size, this->position);
        break;
    }
    const size_t count = std::min(converted, size);
    return count;
}

}
