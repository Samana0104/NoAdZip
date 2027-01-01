#include "NVorbisBook.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_LENGTH = 32;

// How many values a list has, if an entry stands for one of them in each of its places
[[nodiscard]] size_t GetListSize(size_t count, size_t size)
{
    size_t found = static_cast<size_t>(std::floor(std::pow(static_cast<double>(count), 1.0 / static_cast<double>(size))));
    const auto fits = [count, size](size_t candidate)
    {
        size_t product = 1;
        for(size_t place = 0; place < size && product <= count; place++)
        {
            product *= candidate;
        }
        return product <= count;
    };
    while(fits(found + 1))
    {
        found++;
    }
    while(found > 0 && !fits(found))
    {
        found--;
    }
    return found;
}

// A number with a sign and an exponent
[[nodiscard]] float ReadFloat(NVorbisBits& bits)
{
    constexpr int EXPONENT_BASE = 788;
    const quint32 value = bits.Read(32);
    const auto mantissa = static_cast<double>(value & 0x1FFFFF);
    const int exponent = static_cast<int>(value >> 21 & 0x3FF) - EXPONENT_BASE;
    return static_cast<float>(std::ldexp((value & 0x80000000) != 0 ? -mantissa : mantissa, exponent));
}

}

NVorbisBook::NVorbisBook(NVorbisBits& bits)
{
    constexpr quint32 MARK = 0x564342;
    constexpr size_t MAX_COUNT = 1U << 20; // far more than any encoder uses
    if(bits.Read(24) != MARK)
    {
        ThrowDamaged();
    }
    this->size = bits.Read(16);
    this->lengths.resize(bits.Read(24));
    if(this->lengths.size() > MAX_COUNT)
    {
        ThrowUnsupported(QStringLiteral("Vorbis"));
    }
    ReadLengths(bits);
    ReadTable(bits);
    if(bits.IsPastEnd())
    {
        ThrowDamaged();
    }

    const std::vector<quint32> codes = MakeCodes(this->lengths);
    std::vector<quint32> order;
    for(quint32 entry = 0; entry < this->lengths.size(); entry++)
    {
        if(this->lengths[entry] > 0)
        {
            order.push_back(entry);
        }
    }
    if(order.size() == 1)
    {
        this->only = order.front();
        return;
    }
    if(codes.empty() && !order.empty())
    {
        ThrowDamaged();
    }
    std::ranges::sort(order, {}, [&codes](quint32 entry)
                      {
                          return codes[entry];
                      });
    std::vector<NPrefixCode::NItem> items;
    for(const quint32 entry : order)
    {
        items.push_back({ this->lengths[entry], entry });
    }
    this->code = NPrefixCode(items);
}

void NVorbisBook::ReadLengths(NVorbisBits& bits)
{
    constexpr unsigned LENGTH_BITS = 5;
    const bool isOrdered = bits.ReadFlag();
    if(!isOrdered)
    {
        const bool isSparse = bits.ReadFlag();
        for(quint8& length : this->lengths)
        {
            const bool isUsed = !isSparse || bits.ReadFlag();
            length = isUsed ? static_cast<quint8>(bits.Read(LENGTH_BITS) + 1) : 0;
            if(bits.IsPastEnd())
            {
                ThrowDamaged();
            }
        }
        return;
    }
    size_t length = bits.Read(LENGTH_BITS) + size_t{ 1 };
    for(size_t entry = 0; entry < this->lengths.size(); length++)
    {
        const size_t count = bits.Read(static_cast<unsigned>(std::bit_width(this->lengths.size() - entry)));
        if(length > MAX_LENGTH || count > this->lengths.size() - entry)
        {
            ThrowDamaged();
        }
        std::fill_n(this->lengths.begin() + static_cast<ptrdiff_t>(entry), count, static_cast<quint8>(length));
        entry += count;
    }
}

void NVorbisBook::ReadTable(NVorbisBits& bits)
{
    constexpr quint32 NONE = 0;
    constexpr quint32 LIST = 1; // for all combinations of its values
    constexpr quint32 WHOLE = 2;
    constexpr size_t MAX_VALUES = 1U << 22;
    const quint32 kind = bits.Read(4);
    if(kind == NONE)
    {
        return;
    }
    const size_t count = this->lengths.size();
    if(kind > WHOLE || this->size == 0 || count == 0)
    {
        ThrowDamaged();
    }
    if(count * this->size > MAX_VALUES)
    {
        ThrowUnsupported(QStringLiteral("Vorbis"));
    }
    const float lowest = ReadFloat(bits);
    const float step = ReadFloat(bits);
    const unsigned valueBits = bits.Read(4) + 1;
    const bool isSum = bits.ReadFlag();
    const size_t listSize = kind == LIST ? GetListSize(count, this->size) : count * this->size;
    std::vector<float> list;
    for(size_t index = 0; index < listSize && !bits.IsPastEnd(); index++)
    {
        list.push_back(static_cast<float>(bits.Read(valueBits)) * step + lowest);
    }
    if(bits.IsPastEnd() || list.empty())
    {
        ThrowDamaged();
    }
    for(size_t entry = 0; entry < count; entry++)
    {
        float last = 0;
        size_t divisor = 1;
        for(size_t place = 0; place < this->size; place++)
        {
            const size_t index = kind == LIST ? entry / divisor % list.size() : entry * this->size + place;
            const float value = list[index] + last;
            last = isSum ? value : 0;
            this->values.push_back(value);
            divisor = std::min(divisor * list.size(), count);
        }
    }
}

std::vector<quint32> NVorbisBook::MakeCodes(std::span<const quint8> lengths)
{
    // The next free code of each length, and whether there is one
    std::array<std::optional<quint32>, MAX_LENGTH + 1> next;
    std::vector<quint32> codes(lengths.size());
    bool isFirst = true;
    for(size_t entry = 0; entry < lengths.size(); entry++)
    {
        const size_t length = lengths[entry];
        if(length == 0)
        {
            continue;
        }
        if(isFirst)
        {
            // Everything beside the first code is free.
            isFirst = false;
            for(size_t other = 1; other <= length; other++)
            {
                next[other] = 1U << (MAX_LENGTH - other);
            }
            continue;
        }
        size_t from = length;
        while(from > 0 && !next[from])
        {
            from--;
        }
        if(from == 0)
        {
            return {};
        }
        const quint32 code = *next[from];
        next[from].reset();
        codes[entry] = code;
        for(size_t other = from + 1; other <= length; other++)
        {
            next[other] = code + (1U << (MAX_LENGTH - other));
        }
    }
    // Codes that are not used would have no meaning.
    const bool hasFree = std::ranges::any_of(next, [](const std::optional<quint32>& code)
                                             {
                                                 return code.has_value();
                                             });
    return hasFree ? std::vector<quint32>() : codes;
}

quint32 NVorbisBook::Read(NVorbisBits& bits) const
{
    if(this->only)
    {
        bits.GetCodes().Skip(1);
        return *this->only;
    }
    const quint32 entry = this->code.Read(bits.GetCodes());
    return entry;
}

std::span<const float> NVorbisBook::ReadValues(NVorbisBits& bits) const
{
    const quint32 entry = Read(bits);
    if(entry == NPrefixCode::NO_SYMBOL || this->values.empty())
    {
        return {};
    }
    return std::span(this->values).subspan(entry * this->size, this->size);
}

size_t NVorbisBook::GetSize() const
{
    return this->size;
}

size_t NVorbisBook::GetCount() const
{
    return this->lengths.size();
}

bool NVorbisBook::HasValues() const
{
    return !this->values.empty();
}

}
