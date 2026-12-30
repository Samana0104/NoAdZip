#include "NLzmsFilter.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr quint8 CALL = 0xE8;
constexpr quint8 JUMP = 0xE9;
constexpr qint64 MAX_CODE_DISTANCE = 1023; // the data is taken for code this far behind a likely instruction
constexpr size_t ADDRESS_COUNT = 65536;
constexpr size_t TAIL_SIZE = 16; // at the end nothing is changed

constexpr std::array<bool, 256> MakeStartTable()
{
    std::array<bool, 256> table{};
    for(const quint8 value : { 0x48, 0x4C, 0xE8, 0xE9, 0xF0, 0xFF })
    {
        table[value] = true;
    }
    return table;
}

constexpr std::array<bool, 256> IS_START = MakeStartTable(); // bytes with which an instruction can start

}

NLzmsFilter::NLzmsFilter(std::span<quint8> data)
    : data(data)
    , lastCode(-MAX_CODE_DISTANCE - 1)
    , lastUses(ADDRESS_COUNT, -USE_DISTANCE - 1)
{
}

size_t NLzmsFilter::GetOpcodeSize(size_t position) const
{
    const quint8 second = this->data[position + 1];
    const quint8 third = this->data[position + 2];
    const bool isRelative = (third & 0x07) == 0x05; // the address counts from the instruction
    size_t size = 0;
    switch(this->data[position])
    {
    case 0x48: // mov and lea with 64 bits
        size = (second == 0x8B && (third == 0x05 || third == 0x0D)) || (second == 0x8D && isRelative) ? 3 : 0;
        break;
    case 0x4C: // lea with the upper registers
        size = second == 0x8D && isRelative ? 3 : 0;
        break;
    case CALL:
        size = 1;
        break;
    case 0xF0: // lock add
        size = second == 0x83 && third == 0x05 ? 3 : 0;
        break;
    case 0xFF: // indirect call
        size = second == 0x15 ? 2 : 0;
        break;
    default:
        break;
    }
    return size;
}

size_t NLzmsFilter::Restore(size_t position)
{
    if(this->data[position] == JUMP)
    {
        return position + sizeof(quint32); // jumps are never changed
    }
    const size_t opcodeSize = GetOpcodeSize(position);
    if(opcodeSize == 0)
    {
        return position;
    }

    // Many bytes look like a call by chance, so they need better evidence.
    const qint64 maxDistance = this->data[position] == CALL ? MAX_CODE_DISTANCE / 2 : MAX_CODE_DISTANCE;
    const size_t addressPos = position + opcodeSize;
    quint8* const address = this->data.data() + addressPos;
    if(static_cast<qint64>(position) - this->lastCode <= maxDistance)
    {
        qToLittleEndian(qFromLittleEndian<quint32>(address) - static_cast<quint32>(position), address);
    }
    const quint16 target = static_cast<quint16>(position + qFromLittleEndian<quint16>(address));
    const size_t last = addressPos + sizeof(quint32) - 1;
    if(static_cast<qint64>(last) - this->lastUses[target] <= USE_DISTANCE)
    {
        this->lastCode = static_cast<qint64>(last);
    }
    this->lastUses[target] = static_cast<qint64>(last);
    return last;
}

void NLzmsFilter::Run()
{
    if(this->data.size() <= TAIL_SIZE + 1)
    {
        return;
    }
    const size_t end = this->data.size() - TAIL_SIZE;
    for(size_t position = 1; position < end; position++) // the first byte is never the start of an instruction
    {
        if(IS_START[this->data[position]])
        {
            position = Restore(position);
        }
    }
}

}
