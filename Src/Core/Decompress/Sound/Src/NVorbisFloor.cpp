#include "NVorbisFloor.h"

#include "NArchiveError.h"
#include "NVorbisLines.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] const NVorbisBook& GetBook(const NVorbisFloor::NBooks& books, size_t index)
{
    if(index >= books.size())
    {
        ThrowDamaged();
    }
    return books[index];
}

// The curve of a filter, which only the first encoders used
class NFilterFloor final : public NVorbisFloor
{
public:
    NFilterFloor(NVorbisBits& bits, const NBooks& books)
        : order(bits.Read(8))
        , rate(bits.Read(16))
        , barkCount(bits.Read(16))
        , heightBits(bits.Read(6))
        , highest(bits.Read(8))
    {
        constexpr quint32 MAX_HEIGHT_BITS = 32;
        const size_t count = bits.Read(4) + size_t{ 1 };
        for(size_t index = 0; index < count; index++)
        {
            this->books.push_back(bits.Read(8));
            const NVorbisBook& book = GetBook(books, this->books.back());
            if(!book.HasValues())
            {
                ThrowDamaged();
            }
        }
        if(this->order == 0 || this->rate == 0 || this->barkCount == 0 || this->heightBits > MAX_HEIGHT_BITS)
        {
            ThrowDamaged();
        }
    }

    [[nodiscard]] bool ReadCurve(NVorbisBits& bits, const NBooks& allBooks, std::span<float> curve) const override
    {
        const quint32 height = bits.Read(this->heightBits);
        if(height == 0)
        {
            return false;
        }
        const size_t index = bits.Read(static_cast<unsigned>(std::bit_width(this->books.size())));
        if(index >= this->books.size())
        {
            return false;
        }
        const NVorbisBook& book = allBooks[this->books[index]];
        std::vector<float> factors;
        float last = 0;
        while(factors.size() < this->order)
        {
            const std::span<const float> values = book.ReadValues(bits);
            if(values.empty() || bits.IsPastEnd())
            {
                return false;
            }
            for(const float value : values)
            {
                factors.push_back(value + last);
            }
            last = factors.back();
        }
        factors.resize(this->order);
        std::ranges::transform(factors, factors.begin(), [](float factor)
                               {
                                   return 2 * std::cos(factor);
                               });
        Draw(static_cast<float>(height), factors, curve);
        return true;
    }

private:
    [[nodiscard]] static double GetBark(double frequency)
    {
        const double bark = 13.1 * std::atan(0.00074 * frequency) + 2.24 * std::atan(0.0000000185 * frequency * frequency) + 0.0001 * frequency;
        return bark;
    }

    void Draw(float height, std::span<const float> factors, std::span<float> curve) const
    {
        constexpr float DECIBELS = 0.11512925F; // the natural logarithm of one
        const double scale = this->barkCount / GetBark(this->rate / 2.0);
        const auto getPlace = [this, scale, &curve](size_t index)
        {
            const double bark = std::floor(GetBark(this->rate / 2.0 / static_cast<double>(curve.size()) * static_cast<double>(index)) * scale);
            return std::min(static_cast<quint32>(bark), this->barkCount - 1);
        };
        const float highestStep = static_cast<float>((quint64{ 1 } << this->heightBits) - 1);
        for(size_t index = 0; index < curve.size();)
        {
            const quint32 place = getPlace(index);
            const float turn = 2 * std::cos(std::numbers::pi_v<float> * static_cast<float>(place) / static_cast<float>(this->barkCount));
            float even = 0.5F;
            float odd = 0.5F;
            for(size_t step = 0; step + 1 < factors.size(); step += 2)
            {
                odd *= turn - factors[step];
                even *= turn - factors[step + 1];
            }
            if(factors.size() % 2 == 1)
            {
                odd *= turn - factors.back();
                odd *= odd;
                even *= even * (4 - turn * turn);
            }
            else
            {
                odd *= odd * (2 + turn);
                even *= even * (2 - turn);
            }
            const float value = std::exp(DECIBELS * (height * static_cast<float>(this->highest) / (highestStep * std::sqrt(odd + even)) - static_cast<float>(this->highest)));
            for(; index < curve.size() && getPlace(index) == place; index++)
            {
                curve[index] = value;
            }
        }
    }

    quint32 order;
    quint32 rate;
    quint32 barkCount;
    quint32 heightBits;
    quint32 highest; // in decibels
    std::vector<size_t> books;
};

// A curve of straight lines between points
class NLineFloor final : public NVorbisFloor
{
public:
    NLineFloor(NVorbisBits& bits, const NBooks& books)
    {
        const size_t partCount = bits.Read(5);
        size_t kindCount = 0;
        for(size_t part = 0; part < partCount; part++)
        {
            this->parts.push_back(static_cast<quint8>(bits.Read(4)));
            kindCount = std::max<size_t>(kindCount, this->parts.back() + size_t{ 1 });
        }
        for(size_t index = 0; index < kindCount; index++)
        {
            NKind kind;
            kind.size = bits.Read(3) + 1;
            kind.choiceBits = bits.Read(2);
            kind.choiceBook = kind.choiceBits > 0 ? bits.Read(8) : 0;
            static_cast<void>(GetBook(books, kind.choiceBook));
            for(size_t choice = 0; choice < size_t{ 1 } << kind.choiceBits; choice++)
            {
                const quint32 book = bits.Read(8); // one more than its number, or 0
                if(book > 0)
                {
                    static_cast<void>(GetBook(books, book - 1));
                }
                kind.books.push_back(book);
            }
            this->kinds.push_back(std::move(kind));
        }
        const size_t step = bits.Read(2) + size_t{ 1 };
        const unsigned placeBits = bits.Read(4);
        std::vector<size_t> places{ 0, size_t{ 1 } << placeBits };
        for(const quint8 part : this->parts)
        {
            for(size_t index = 0; index < this->kinds[part].size; index++)
            {
                places.push_back(bits.Read(placeBits));
            }
        }
        if(bits.IsPastEnd() || !NVorbisLines::AreDifferent(places))
        {
            ThrowDamaged();
        }
        this->lines.emplace(std::move(places), step);
    }

    [[nodiscard]] bool ReadCurve(NVorbisBits& bits, const NBooks& books, std::span<float> curve) const override
    {
        if(!bits.ReadFlag())
        {
            return false;
        }
        const unsigned heightBits = this->lines->GetHeightBits();
        std::vector<int> numbers{ static_cast<int>(bits.Read(heightBits)), static_cast<int>(bits.Read(heightBits)) };
        for(const quint8 part : this->parts)
        {
            const NKind& kind = this->kinds[part];
            quint32 choices = kind.choiceBits > 0 ? books[kind.choiceBook].Read(bits) : 0;
            for(size_t index = 0; index < kind.size; index++)
            {
                const quint32 book = kind.books[choices & ((1U << kind.choiceBits) - 1)];
                choices >>= kind.choiceBits;
                numbers.push_back(book > 0 ? static_cast<int>(books[book - 1].Read(bits)) : 0);
            }
        }
        if(bits.IsPastEnd())
        {
            return false;
        }
        this->lines->Draw(numbers, curve);
        return true;
    }

private:
    struct NKind
    {
        size_t size = 0;
        unsigned choiceBits = 0;
        size_t choiceBook = 0;
        std::vector<quint32> books;
    };

    std::vector<quint8> parts; // their kinds
    std::vector<NKind> kinds;
    std::optional<NVorbisLines> lines;
};

}

NVorbisFloorPtr NVorbisFloor::Make(NVorbisBits& bits, const NBooks& books)
{
    constexpr quint32 FILTER = 0;
    constexpr quint32 LINES = 1;
    const quint32 kind = bits.Read(16);
    if(kind > LINES)
    {
        ThrowDamaged();
    }
    NVorbisFloorPtr floor;
    if(kind == FILTER)
    {
        floor = std::make_unique<NFilterFloor>(bits, books);
    }
    else
    {
        floor = std::make_unique<NLineFloor>(bits, books);
    }
    return floor;
}

}
