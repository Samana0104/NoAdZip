#include "NAceCodes.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

struct NSymbolLength
{
    quint8 length = 0;
    quint16 symbol = 0;
};

// Longest codes first. Symbols with equal lengths end up in the order in which this kind of quicksort leaves them,
// so another way to sort would give other codes.
void SortLikeAce(std::span<NSymbolLength> items, ptrdiff_t left, ptrdiff_t right)
{
    const auto at = [items](ptrdiff_t index) -> NSymbolLength&
    {
        return items[static_cast<size_t>(index)];
    };
    const auto sortRest = [&](ptrdiff_t from, ptrdiff_t to)
    {
        if(from + 1 < to)
        {
            SortLikeAce(items, from, to);
        }
        else if(from < to && at(from).length < at(to).length)
        {
            std::swap(at(from), at(to));
        }
    };
    ptrdiff_t low = left;
    ptrdiff_t high = right;
    const quint8 pivot = at(right).length;
    do
    {
        while(at(low).length > pivot)
        {
            low++;
        }
        while(at(high).length < pivot)
        {
            high--;
        }
        if(low <= high)
        {
            std::swap(at(low), at(high));
            low++;
            high--;
        }
    } while(low < high);
    sortRest(left, high);
    sortRest(low, right);
}

}

void NAceCodes::ThrowInvalid()
{
    ThrowDamaged();
}

void NAceCodes::Build(std::span<quint8> lengths, unsigned maxBits)
{
    std::vector<NSymbolLength> items(lengths.size());
    for(size_t symbol = 0; symbol < items.size(); symbol++)
    {
        items[symbol] = { lengths[symbol], static_cast<quint16>(symbol) };
    }
    SortLikeAce(items, 0, static_cast<ptrdiff_t>(items.size()) - 1);

    size_t used = 0;
    while(used < items.size() && items[used].length != 0)
    {
        used++;
    }
    if(used < 2)
    {
        // A single symbol always takes one bit.
        used = 1;
        lengths[items.front().symbol] = 1;
    }

    this->table.fill(0);
    this->tableBits = maxBits;
    const size_t tableSize = size_t{ 1 } << maxBits;
    size_t slot = 0;
    for(size_t index = used; index > 0; index--)
    {
        const NSymbolLength& item = items[index - 1];
        const size_t repeat = item.length <= maxBits ? tableSize >> item.length : 0;
        if(repeat == 0 || repeat > tableSize - slot)
        {
            ThrowDamaged();
        }
        const quint32 entry = (static_cast<quint32>(item.symbol) << SYMBOL_SHIFT) | lengths[item.symbol];
        std::fill_n(this->table.begin() + static_cast<ptrdiff_t>(slot), repeat, entry);
        slot += repeat;
    }
}

void NAceCodes::Read(NMsbBitReader& reader, unsigned maxBits, size_t maxSymbols)
{
    constexpr unsigned COUNT_BITS = 9;
    constexpr unsigned MAX_LENGTH_BITS = 7; // of the codes for the lengths
    constexpr size_t MIN_ZEROS = 4;
    std::array<quint8, size_t{ 1 } << COUNT_BITS> lengths{};
    reader.Fill();
    const size_t count = std::min<size_t>(reader.Take(COUNT_BITS) + 1, maxSymbols + 1);
    const quint32 minLength = reader.Take(4);
    const quint32 modulus = reader.Take(4);

    std::array<quint8, 16> lengthLengths{};
    const std::span<quint8> usedLengths = std::span(lengthLengths).first(modulus + 1);
    for(quint8& length : usedLengths)
    {
        length = static_cast<quint8>(reader.Read(3));
    }
    Build(usedLengths, MAX_LENGTH_BITS);

    size_t index = 0;
    while(index < count)
    {
        reader.Fill();
        const quint32 symbol = Decode(reader);
        if(symbol < modulus)
        {
            lengths[index++] = static_cast<quint8>(symbol);
        }
        else
        {
            index += reader.Take(4) + MIN_ZEROS;
        }
    }

    // Each length is stored as the difference to the one before.
    const std::span<quint8> symbolLengths = std::span(lengths).first(count);
    if(modulus > 0)
    {
        for(size_t symbol = 1; symbol < symbolLengths.size(); symbol++)
        {
            symbolLengths[symbol] = static_cast<quint8>((symbolLengths[symbol] + symbolLengths[symbol - 1]) % modulus);
        }
    }
    for(quint8& length : symbolLengths)
    {
        length = length > 0 ? static_cast<quint8>(length + minLength) : 0;
    }
    Build(symbolLengths, maxBits);
}

}
