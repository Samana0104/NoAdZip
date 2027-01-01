#include "NPrefixCode.h"

namespace NoAdZip
{

NPrefixCode::NPrefixCode(std::span<const NItem> items)
    : items(items.begin(), items.end())
{
    Build();
}

NPrefixCode::NPrefixCode(std::span<const quint16> items)
{
    for(const quint16 item : items)
    {
        this->items.push_back({ static_cast<quint8>(item >> 8), static_cast<quint32>(item & 0xFF) });
    }
    Build();
}

void NPrefixCode::Build()
{
    constexpr unsigned TOP = 32;
    quint64 start = 0;
    for(const NItem& item : this->items)
    {
        this->starts.push_back(static_cast<quint32>(start));
        if(item.symbol >= this->codes.size())
        {
            this->codes.resize(size_t{ item.symbol } + 1);
        }
        this->codes[item.symbol] = { static_cast<quint32>(start >> (TOP - item.length)), item.length };
        start += 1ULL << (TOP - item.length);
    }
    size_t place = 0;
    for(quint32 first = 0; first < 1U << FAST_BITS && !this->items.empty(); first++)
    {
        const quint32 bits = first << (TOP - FAST_BITS);
        while(place + 1 < this->starts.size() && this->starts[place + 1] <= bits)
        {
            place++;
        }
        this->places.push_back(static_cast<quint32>(place));
    }
}

quint32 NPrefixCode::Read(NBitSpan& bits) const
{
    constexpr unsigned TOP = 32;
    if(this->items.empty())
    {
        return NO_SYMBOL;
    }
    const quint32 next = bits.Peek(TOP);
    size_t place = this->places[next >> (TOP - FAST_BITS)];
    while(place + 1 < this->starts.size() && this->starts[place + 1] <= next)
    {
        place++;
    }
    const NItem& item = this->items[place];
    // Codes of other files can have a hole at the end.
    const bool isKnown = item.length > 0 && (next - this->starts[place]) >> (TOP - item.length) == 0;
    bits.Skip(item.length);
    return isKnown ? item.symbol : NO_SYMBOL;
}

const NPrefixCode::NCode& NPrefixCode::GetCode(quint32 symbol) const
{
    return this->codes[symbol];
}

bool NPrefixCode::IsEmpty() const
{
    return this->items.empty();
}

}
