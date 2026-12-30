#include "NLzmsBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NLzmsCode.h"
#include "NLzmsFilter.h"

namespace NoAdZip
{

namespace
{

constexpr size_t REPEAT_COUNT = 3; // the last distances have short codes
constexpr size_t LENGTH_SLOTS = 54;
constexpr size_t DISTANCE_SLOTS = 799;
constexpr size_t POWER_COUNT = 8;

// Numbers are stored as a slot and extra bits.
template <size_t COUNT>
struct NSlots
{
    std::array<quint32, COUNT> bases{};
    std::array<quint8, COUNT> extraBits{};
};

// runs[n]: how many slots have a distance of 2^n to the next one
template <size_t COUNT, size_t RUN_COUNT>
constexpr NSlots<COUNT> MakeSlots(const std::array<quint8, RUN_COUNT>& runs)
{
    constexpr quint8 LAST_EXTRA_BITS = 30;
    NSlots<COUNT> slotTable;
    quint32 base = 0;
    size_t slot = 0;
    for(size_t power = 0; power < runs.size(); power++)
    {
        for(quint8 index = 0; index < runs[power]; index++)
        {
            base += 1U << power;
            if(slot > 0)
            {
                slotTable.extraBits[slot - 1] = static_cast<quint8>(power);
            }
            slotTable.bases[slot] = base;
            slot++;
        }
    }
    slotTable.extraBits[COUNT - 1] = LAST_EXTRA_BITS;
    return slotTable;
}

constexpr auto LENGTHS = MakeSlots<LENGTH_SLOTS>(std::array<quint8, 17>{ 27, 4, 6, 4, 5, 2, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 1 });
constexpr auto DISTANCES = MakeSlots<DISTANCE_SLOTS>(std::array<quint8, 21>{ 9, 0, 9, 7, 10, 15, 15, 20, 20, 30, 33, 40, 42, 45, 60, 73, 80, 85, 95, 105, 6 });

// A bit whose probability depends on the bits before it. STATES is a power of two.
template <size_t STATES>
class NLzmsBit final
{
public:
    [[nodiscard]] quint32 GetProbability() const
    {
        // Never quite sure
        return std::clamp<quint32>(this->models[this->state].zeroCount, 1, 63);
    }

    void Update(quint32 bit)
    {
        NModel& model = this->models[this->state];
        model.zeroCount += static_cast<quint32>(model.history >> 63) - bit;
        model.history = (model.history << 1) | bit;
        this->state = ((this->state << 1) | bit) & (STATES - 1);
    }

private:
    struct NModel
    {
        quint32 zeroCount = 48; // in the last 64 bits
        quint64 history = 0x55555555;
    };

    std::array<NModel, STATES> models{};
    size_t state = 0;
};

// Reads the bits that choose between the kinds of items, from the start of the data.
class NLzmsRange final
{
public:
    static constexpr size_t MIN_SIZE = 2 * sizeof(quint16);

    explicit NLzmsRange(std::span<const quint8> data)
        : next(data.data())
        , end(data.data() + data.size())
    {
        this->code = NextWord() << 16;
        this->code |= NextWord();
    }

    template <size_t STATES>
    [[nodiscard]] inline bool Decode(NLzmsBit<STATES>& bit)
    {
        constexpr unsigned PROBABILITY_BITS = 6;
        if((this->range >> 16) == 0)
        {
            this->range <<= 16;
            this->code = (this->code << 16) | NextWord();
        }
        const quint32 bound = (this->range >> PROBABILITY_BITS) * bit.GetProbability();
        const bool isSet = this->code >= bound;
        if(isSet)
        {
            this->range -= bound;
            this->code -= bound;
        }
        else
        {
            this->range = bound;
        }
        bit.Update(isSet ? 1 : 0);
        return isSet;
    }

private:
    [[nodiscard]] quint32 NextWord()
    {
        quint32 word = 0;
        if(this->next != this->end)
        {
            word = qFromLittleEndian<quint16>(this->next);
            this->next += sizeof(quint16);
        }
        return word;
    }

    const quint8* next;
    const quint8* end;
    quint32 range = 0xFFFFFFFF;
    quint32 code = 0;
};

// The last distances. One that was used in the item just before counts as not yet added.
template <typename TValue>
class NRecentList final
{
public:
    NRecentList()
    {
        std::iota(this->values.begin(), this->values.end(), TValue{ 1 });
    }

    void Add(TValue value)
    {
        std::shift_right(this->values.begin(), this->values.end(), 1);
        this->values[0] = value;
    }

    // Moves the value to the front.
    [[nodiscard]] TValue Use(size_t index, bool isAfterSameKind)
    {
        const size_t position = index + (isAfterSameKind ? 1 : 0);
        const TValue value = this->values[position];
        for(size_t target = position; target > 0; target--)
        {
            this->values[target] = this->values[target - 1];
        }
        this->values[0] = value;
        return value;
    }

private:
    std::array<TValue, REPEAT_COUNT + 1> values{};
};

class NLzmsDecoder final
{
public:
    NLzmsDecoder(std::span<const quint8> packed, std::span<quint8> out)
        : range(packed)
        , reader(packed)
        , out(out)
        , distances(CountSlots(out.size()), DISTANCE_INTERVAL)
        , deltaDistances(CountSlots(out.size()), DISTANCE_INTERVAL)
    {
    }

    void Run()
    {
        NItemKind previous = NItemKind::LITERAL;
        while(this->position < this->out.size())
        {
            this->reader.Fill();
            if(!this->range.Decode(this->isMatch))
            {
                this->out[this->position] = static_cast<quint8>(this->literals.Decode(this->reader));
                this->position++;
                previous = NItemKind::LITERAL;
            }
            else if(!this->range.Decode(this->isDelta))
            {
                CopyMatch(previous == NItemKind::MATCH);
                previous = NItemKind::MATCH;
            }
            else
            {
                CopyDelta(previous == NItemKind::DELTA);
                previous = NItemKind::DELTA;
            }
        }
    }

private:
    static constexpr quint32 LITERAL_INTERVAL = 1024;
    static constexpr quint32 LENGTH_INTERVAL = 512;
    static constexpr quint32 POWER_INTERVAL = 512;
    static constexpr quint32 DISTANCE_INTERVAL = 1024;
    static constexpr unsigned POWER_SHIFT = 32;

    enum class NItemKind
    {
        LITERAL,
        MATCH,
        DELTA
    };
    using NDistanceCode = NLzmsCode<DISTANCE_SLOTS>;
    using NRepeatBits = std::array<NLzmsBit<64>, REPEAT_COUNT - 1>;

    // The number of slots that a block of this size can use
    [[nodiscard]] static size_t CountSlots(size_t size)
    {
        const auto next = std::ranges::upper_bound(DISTANCES.bases, static_cast<quint32>(size - 1));
        return std::max<size_t>(static_cast<size_t>(next - DISTANCES.bases.begin()), 1);
    }

    [[nodiscard]] size_t ReadRepeatIndex(NRepeatBits& bits)
    {
        size_t index = 0;
        while(index < bits.size() && this->range.Decode(bits[index]))
        {
            index++;
        }
        return index;
    }

    [[nodiscard]] quint32 ReadDistance(NDistanceCode& code)
    {
        this->reader.Fill();
        const quint32 slot = code.Decode(this->reader);
        return DISTANCES.bases[slot] + this->reader.Take(DISTANCES.extraBits[slot]);
    }

    [[nodiscard]] size_t ReadLength()
    {
        this->reader.Fill();
        const quint32 slot = this->lengths.Decode(this->reader);
        const size_t length = LENGTHS.bases[slot] + this->reader.Take(LENGTHS.extraBits[slot]);
        if(length > this->out.size() - this->position)
        {
            ThrowDamaged();
        }
        return length;
    }

    void CopyMatch(bool isAfterMatch)
    {
        size_t distance = 0;
        if(this->range.Decode(this->isRepeat))
        {
            distance = this->recentDistances.Use(ReadRepeatIndex(this->repeatBits), isAfterMatch);
        }
        else
        {
            distance = ReadDistance(this->distances);
            this->recentDistances.Add(static_cast<quint32>(distance));
        }
        const size_t length = ReadLength();
        if(distance > this->position)
        {
            ThrowDamaged();
        }
        quint8* const target = this->out.data() + this->position;
        const quint8* const source = target - distance;
        if(distance >= length)
        {
            std::memcpy(target, source, length);
        }
        else
        {
            for(size_t index = 0; index < length; index++)
            {
                target[index] = source[index];
            }
        }
        this->position += length;
    }

    // Copies the differences between bytes instead of the bytes. This suits tables and pictures.
    void CopyDelta(bool isAfterDelta)
    {
        quint64 pair = 0;
        if(this->range.Decode(this->isDeltaRepeat))
        {
            pair = this->recentDeltas.Use(ReadRepeatIndex(this->deltaRepeatBits), isAfterDelta);
        }
        else
        {
            this->reader.Fill();
            const quint64 power = this->powers.Decode(this->reader);
            pair = (power << POWER_SHIFT) | ReadDistance(this->deltaDistances);
            this->recentDeltas.Add(pair);
        }
        const size_t length = ReadLength();
        const unsigned power = static_cast<unsigned>(pair >> POWER_SHIFT);
        const size_t span = size_t{ 1 } << power;
        const quint64 distance = (pair & 0xFFFFFFFF) << power;
        if(distance + span > this->position)
        {
            ThrowDamaged();
        }
        quint8* const target = this->out.data() + this->position;
        const quint8* const source = target - distance;
        for(size_t index = 0; index < length; index++)
        {
            target[index] = static_cast<quint8>(source[index] + *(target + index - span) - *(source + index - span));
        }
        this->position += length;
    }

    NLzmsRange range;
    NLzmsBitReader reader;
    std::span<quint8> out;
    size_t position = 0;
    NLzmsBit<16> isMatch;
    NLzmsBit<32> isDelta;
    NLzmsBit<64> isRepeat;
    NLzmsBit<64> isDeltaRepeat;
    NRepeatBits repeatBits;
    NRepeatBits deltaRepeatBits;
    NRecentList<quint32> recentDistances;
    NRecentList<quint64> recentDeltas;
    NLzmsCode<256> literals{ 256, LITERAL_INTERVAL };
    NLzmsCode<LENGTH_SLOTS> lengths{ LENGTH_SLOTS, LENGTH_INTERVAL };
    NLzmsCode<POWER_COUNT> powers{ POWER_COUNT, POWER_INTERVAL };
    NDistanceCode distances;
    NDistanceCode deltaDistances;
};

}

void NLzmsBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    if(packed.size() < NLzmsRange::MIN_SIZE || packed.size() % sizeof(quint16) != 0 || out.empty())
    {
        ThrowDamaged();
    }
    const auto decoder = std::make_unique<NLzmsDecoder>(packed, out); // too large for the stack
    decoder->Run();
    NLzmsFilter(out).Run();
}

}
