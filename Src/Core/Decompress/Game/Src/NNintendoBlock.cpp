#include "NNintendoBlock.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 SHORT_KIND = 0x10;
constexpr quint8 LONG_KIND = 0x11;
constexpr size_t MAX_SIZE = 256ULL * 1024 * 1024;

struct NToken
{
    size_t size = 0;
    size_t distance = 0; // 0 for one byte that is copied as it is
};

// Goes through the packed data. Each byte of flags is followed by eight tokens.
class NTokenReader final
{
public:
    explicit NTokenReader(std::span<const quint8> packed)
        : packed(packed)
        , isLong(packed.front() == LONG_KIND)
    {
        this->position = sizeof(quint32);
        if(qFromLittleEndian<quint32>(packed.data()) >> 8 == 0)
        {
            this->position += sizeof(quint32);
        }
    }

    // Returns an empty value if the data ends too early.
    [[nodiscard]] std::optional<NToken> Next()
    {
        if(this->flagCount == 0)
        {
            this->flags = Take();
            this->flagCount = 8;
        }
        const bool isMatch = (this->flags & 0x80) != 0;
        this->flags = static_cast<quint8>(this->flags << 1);
        this->flagCount--;
        NToken token{ 1, 0 };
        if(isMatch)
        {
            const size_t first = Take();
            const size_t kind = first >> 4;
            size_t low = first; // its lowest four bits are the highest ones of the distance
            token.size = kind + (this->isLong ? 1 : 3);
            if(this->isLong && kind == 0)
            {
                constexpr size_t MIN_MEDIUM = 0x11;
                low = Take();
                token.size = ((first & 0xF) << 4 | low >> 4) + MIN_MEDIUM;
            }
            else if(this->isLong && kind == 1)
            {
                constexpr size_t MIN_LARGE = 0x111;
                const size_t middle = Take();
                low = Take();
                token.size = ((first & 0xF) << 12 | middle << 4 | low >> 4) + MIN_LARGE;
            }
            token.distance = ((low & 0xF) << 8 | Take()) + 1;
        }
        else
        {
            this->literal = Take();
        }
        std::optional<NToken> result;
        if(!this->isAtEnd)
        {
            result = token;
        }
        return result;
    }

    [[nodiscard]] quint8 GetLiteral() const
    {
        return this->literal;
    }

    [[nodiscard]] std::span<const quint8> GetRest() const
    {
        const std::span<const quint8> rest = this->packed.subspan(this->position);
        return rest;
    }

private:
    [[nodiscard]] quint8 Take()
    {
        quint8 value = 0;
        if(this->position < this->packed.size())
        {
            value = this->packed[this->position];
            this->position++;
        }
        else
        {
            this->isAtEnd = true;
        }
        return value;
    }

    std::span<const quint8> packed;
    bool isLong;
    size_t position = 0;
    quint8 flags = 0;
    int flagCount = 0;
    quint8 literal = 0;
    bool isAtEnd = false;
};

struct NFooter
{
    size_t packedSize = 0;
    size_t footerSize = 0;
    size_t addedSize = 0;
};

[[nodiscard]] std::optional<NFooter> ReadFooter(std::span<const quint8> footer, size_t fileSize)
{
    constexpr size_t MAX_FOOTER_SIZE = 11; // the usual one and up to three bytes of padding
    std::optional<NFooter> result;
    if(footer.size() >= NNintendoBlock::FOOTER_SIZE)
    {
        const quint8* const end = footer.data() + footer.size();
        const quint32 sizes = qFromLittleEndian<quint32>(end - NNintendoBlock::FOOTER_SIZE);
        const NFooter fields{ sizes & 0xFFFFFF, sizes >> 24, qFromLittleEndian<quint32>(end - sizeof(quint32)) };
        if(fields.footerSize >= NNintendoBlock::FOOTER_SIZE && fields.footerSize <= MAX_FOOTER_SIZE && fields.packedSize > fields.footerSize && fields.packedSize <= fileSize && fields.addedSize > 0 && fields.addedSize <= MAX_SIZE)
        {
            result = fields;
        }
    }
    return result;
}

}

std::optional<size_t> NNintendoBlock::GetSize(std::span<const quint8> head)
{
    std::optional<size_t> size;
    if(head.size() >= HEADER_SIZE && (head.front() == SHORT_KIND || head.front() == LONG_KIND))
    {
        size = qFromLittleEndian<quint32>(head.data()) >> 8;
        if(*size == 0)
        {
            size = qFromLittleEndian<quint32>(head.data() + sizeof(quint32));
        }
        if(*size == 0 || *size > MAX_SIZE)
        {
            size.reset();
        }
    }
    return size;
}

bool NNintendoBlock::IsPacked(std::span<const quint8> packed)
{
    constexpr size_t MAX_PADDING = 32;
    const std::optional<size_t> size = GetSize(packed);
    if(!size)
    {
        return false;
    }
    NTokenReader reader(packed);
    size_t done = 0;
    while(done < *size)
    {
        const std::optional<NToken> token = reader.Next();
        if(!token || token->distance > done || token->size > *size - done)
        {
            return false;
        }
        done += token->size;
    }
    const std::span<const quint8> rest = reader.GetRest();
    const bool isPadding = rest.size() < MAX_PADDING && std::ranges::all_of(rest, [](quint8 value)
                                                                            {
                                                                                return value == 0 || value == 0xFF;
                                                                            });
    return isPadding;
}

std::vector<quint8> NNintendoBlock::Unpack(std::span<const quint8> packed, size_t maxSize)
{
    const std::optional<size_t> size = GetSize(packed);
    if(!size)
    {
        ThrowDamaged();
    }
    const size_t wanted = std::min(*size, maxSize);
    std::vector<quint8> out;
    NTokenReader reader(packed);
    while(out.size() < wanted)
    {
        const std::optional<NToken> token = reader.Next();
        if(!token || token->distance > out.size())
        {
            ThrowDamaged();
        }
        if(token->distance == 0)
        {
            out.push_back(reader.GetLiteral());
            continue;
        }
        const size_t count = std::min(token->size, wanted - out.size());
        for(size_t index = 0; index < count; index++)
        {
            out.push_back(out[out.size() - token->distance]);
        }
    }
    return out;
}

std::optional<size_t> NNintendoBlock::GetBackwardSize(std::span<const quint8> footer, size_t fileSize)
{
    const std::optional<NFooter> fields = ReadFooter(footer, fileSize);
    std::optional<size_t> size;
    if(fields)
    {
        size = fileSize + fields->addedSize;
    }
    return size;
}

std::vector<quint8> NNintendoBlock::UnpackBackward(std::span<const quint8> packed)
{
    constexpr size_t MIN_MATCH = 3;
    const std::optional<NFooter> footer = ReadFooter(packed, packed.size());
    if(!footer)
    {
        ThrowDamaged();
    }
    const size_t start = packed.size() - footer->packedSize; // the data before it is not packed
    size_t in = packed.size() - footer->footerSize;
    size_t out = packed.size() + footer->addedSize;
    std::vector<quint8> data(out);
    std::ranges::copy(packed.first(start), data.begin());
    const auto take = [&packed, &in, start]
    {
        if(in <= start)
        {
            ThrowDamaged();
        }
        in--;
        return packed[in];
    };
    while(out > start)
    {
        quint8 flags = take();
        for(int bit = 0; bit < 8 && out > start; bit++, flags = static_cast<quint8>(flags << 1))
        {
            if((flags & 0x80) == 0)
            {
                out--;
                data[out] = take();
                continue;
            }
            const size_t high = take();
            const size_t match = high << 8 | take();
            const size_t distance = (match & 0xFFF) + MIN_MATCH;
            const size_t count = std::min((match >> 12) + MIN_MATCH, out - start);
            if(distance > data.size() - out)
            {
                ThrowDamaged();
            }
            for(size_t index = 0; index < count; index++)
            {
                out--;
                data[out] = data[out + distance];
            }
        }
    }
    return data;
}

}
