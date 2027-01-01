#include "NMpegPacker.h"

#include "NAttackFinder.h"
#include "NMpegTables.h"
#include "NMsbBitWriter.h"
#include "NStepFinder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t VALUES = NMpegHead::GRANULE_SIZE;
constexpr size_t WINDOWS = NMpegBands::WINDOW_COUNT;
constexpr size_t SHORT_VALUES = VALUES / WINDOWS;
constexpr float HEARING_POWER = 0.5F; // of the spectrum that the splitter makes
constexpr int NO_GAIN = 210;
constexpr int MAX_GAIN = 255;
constexpr int WINDOW_STEP = 8; // in quarters of a power of 2
constexpr int MAX_WINDOW_GAIN = 7;
constexpr int SMALL_STEP = 2;
constexpr int LARGE_STEP = 4;
constexpr quint32 TOO_MANY = 1U << 24; // bits
constexpr quint32 MAX_PART_BITS = 4095;

using NGranule = NMpegHybridFilter::NGranule;
using NNumbers = std::array<qint32, VALUES>;

[[nodiscard]] std::vector<size_t> GetEdges(size_t table, bool isShort)
{
    std::vector<size_t> edges{ 0 };
    const std::span<const quint8> sizes = isShort ? std::span<const quint8>(NMpegTables::SHORT_SIZES[table]) : std::span<const quint8>(NMpegTables::LONG_SIZES[table]);
    for(const quint8 size : sizes)
    {
        edges.push_back(edges.back() + size);
    }
    return edges;
}

// How the numbers of a granule are stored
struct NCodePlan
{
    quint32 bits = TOO_MANY;
    size_t pairEnd = 0; // of the numbers that are stored in pairs
    size_t quadEnd = 0; // of the ones in groups of four, which are not larger than 1
    std::array<size_t, 2> regionBands{};
    std::array<quint8, 3> tables{};
    bool hasPlainQuads = false;
};

// Finds the best tables for the numbers.
class NCodeFinder final
{
public:
    // isSplit: the regions have a fixed size
    NCodeFinder(const NNumbers& numbers, const NMpegBands& bands, bool isFixed)
        : numbers(&numbers)
        , bands(&bands)
    {
        size_t end = VALUES;
        while(end > 0 && numbers[end - 1] == 0 && numbers[end - 2] == 0)
        {
            end -= 2;
        }
        size_t pairEnd = end;
        while(pairEnd >= 4 && std::ranges::all_of(std::span(numbers).subspan(pairEnd - 4, 4), [](qint32 number)
                                                  {
                                                      return std::abs(number) <= 1;
                                                  }))
        {
            pairEnd -= 4;
        }
        this->plan.pairEnd = pairEnd;
        this->plan.quadEnd = end + (end - pairEnd) % 4;
        if(this->plan.quadEnd > VALUES)
        {
            // There is no room for the last group of four.
            this->plan.pairEnd += 2;
            this->plan.quadEnd = VALUES;
        }
        const quint32 quadBits = CountQuads();
        CountPairs();
        if(isFixed)
        {
            FindFixed();
        }
        else
        {
            FindRegions();
        }
        this->plan.bits = std::min(TOO_MANY, this->plan.bits + quadBits);
    }

    [[nodiscard]] const NCodePlan& Get() const
    {
        return this->plan;
    }

private:
    static constexpr std::array<quint8, 15> TABLES{ 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 24 };
    static constexpr std::array<quint8, 15> HIGHEST{ 1, 2, 2, 3, 3, 5, 5, 5, 7, 7, 7, 15, 15, 15, 15 };
    static constexpr size_t LONG_TABLES = 13; // The first table with more bits for large numbers. Eight of each kind follow.
    static constexpr quint32 LARGE = 15;

    struct NRegion
    {
        quint32 bits = TOO_MANY;
        quint8 table = 0;
    };

    [[nodiscard]] static const std::array<std::array<quint8, 256>, TABLES.size()>& GetLengths()
    {
        static const std::array<std::array<quint8, 256>, TABLES.size()> LENGTHS = []
        {
            std::array<std::array<quint8, 256>, TABLES.size()> lengths{};
            for(size_t table = 0; table < TABLES.size(); table++)
            {
                for(quint32 first = 0; first <= HIGHEST[table]; first++)
                {
                    for(quint32 second = 0; second <= HIGHEST[table]; second++)
                    {
                        lengths[table][first << 4 | second] = NMpegTables::GetPairs(TABLES[table]).GetCode(first << 4 | second).length;
                    }
                }
            }
            return lengths;
        }();
        return LENGTHS;
    }

    quint32 CountQuads()
    {
        quint32 usual = 0;
        quint32 plain = 0;
        for(size_t index = this->plan.pairEnd; index < this->plan.quadEnd; index += 4)
        {
            quint32 quad = 0;
            for(size_t place = 0; place < 4; place++)
            {
                quad = quad << 1 | ((*this->numbers)[index + place] != 0 ? 1U : 0U);
            }
            const quint32 signs = static_cast<quint32>(std::popcount(quad));
            usual += signs + NMpegTables::GetQuads(false).GetCode(quad).length;
            plain += signs + NMpegTables::GetQuads(true).GetCode(quad).length;
        }
        this->plan.hasPlainQuads = plain < usual;
        return std::min(usual, plain);
    }

    // For each table and band: the bits of all pairs before it
    void CountPairs()
    {
        const auto& lengths = GetLengths();
        std::array<quint32, TABLES.size()> sums{};
        quint32 larges = 0;
        quint32 signs = 0;
        for(const NMpegBands::NBand& band : this->bands->bands)
        {
            if(band.start >= this->plan.pairEnd)
            {
                break;
            }
            quint32 highest = 0;
            for(size_t index = band.start; index < std::min(band.start + band.size, this->plan.pairEnd); index += 2)
            {
                const quint32 first = static_cast<quint32>(std::abs((*this->numbers)[index]));
                const quint32 second = static_cast<quint32>(std::abs((*this->numbers)[index + 1]));
                const quint32 pair = std::min(first, LARGE) << 4 | std::min(second, LARGE);
                for(size_t table = 0; table < sums.size(); table++)
                {
                    sums[table] += lengths[table][pair];
                }
                signs += (first != 0 ? 1U : 0U) + (second != 0 ? 1U : 0U);
                larges += (first >= LARGE ? 1U : 0U) + (second >= LARGE ? 1U : 0U);
                highest = std::max({ highest, first, second });
            }
            this->count++;
            this->sums[this->count] = sums;
            this->larges[this->count] = larges;
            this->signs[this->count] = signs;
            this->highest[this->count - 1] = highest;
        }
    }

    [[nodiscard]] NRegion FindTable(size_t first, size_t end) const
    {
        NRegion best;
        const quint32 highest = first < end ? *std::ranges::max_element(std::span(this->highest).subspan(first, end - first)) : 0;
        if(highest == 0)
        {
            best.bits = 0;
            return best;
        }
        const quint32 signs = this->signs[end] - this->signs[first];
        for(size_t table = 0; table < TABLES.size(); table++)
        {
            quint32 bits = this->sums[end][table] - this->sums[first][table];
            quint8 number = TABLES[table];
            if(table >= LONG_TABLES)
            {
                const quint8 groupEnd = number + 8;
                while(number < groupEnd && highest - std::min(highest, LARGE) >= 1U << NMpegTables::MORE_BITS[number])
                {
                    number++;
                }
                bits = number == groupEnd ? TOO_MANY : bits + (this->larges[end] - this->larges[first]) * NMpegTables::MORE_BITS[number];
            }
            else if(highest > HIGHEST[table])
            {
                continue;
            }
            if(bits + signs < best.bits)
            {
                best = { bits + signs, number };
            }
        }
        return best;
    }

    void Use(size_t firstEnd, size_t secondEnd)
    {
        const std::array<NRegion, 3> regions{ FindTable(0, std::min(firstEnd, this->count)), FindTable(std::min(firstEnd, this->count), std::min(secondEnd, this->count)), FindTable(std::min(secondEnd, this->count), this->count) };
        const quint32 bits = regions[0].bits + regions[1].bits + regions[2].bits;
        if(bits < this->plan.bits)
        {
            this->plan.bits = bits;
            this->plan.regionBands = { firstEnd, secondEnd };
            this->plan.tables = { regions[0].table, regions[1].table, regions[2].table };
        }
    }

    void FindFixed()
    {
        const bool isLong = this->bands->longCount == this->bands->bands.size();
        Use(isLong ? 8 : 9, this->bands->bands.size());
    }

    void FindRegions()
    {
        constexpr size_t MAX_FIRST = 16;
        constexpr size_t MAX_SECOND = 8;
        for(size_t first = 1; first <= MAX_FIRST && (first == 1 || first <= this->count); first++)
        {
            for(size_t second = 1; second <= MAX_SECOND && (second == 1 || first + second <= this->count); second++)
            {
                if(first + second < this->bands->bands.size())
                {
                    Use(first, first + second);
                }
            }
        }
    }

    static constexpr size_t MAX_BANDS = 40;

    const NNumbers* numbers;
    const NMpegBands* bands;
    NCodePlan plan;
    size_t count = 0; // of bands with pairs
    std::array<std::array<quint32, TABLES.size()>, MAX_BANDS> sums{};
    std::array<quint32, MAX_BANDS> larges{};
    std::array<quint32, MAX_BANDS> signs{};
    std::array<quint32, MAX_BANDS> highest{};
};

// One granule of one channel
class NPart final
{
public:
    // spectrum: as the splitter returns it. limits: for each band
    NPart(const NGranule& spectrum, NMpegSplitter::NBlockKind kind, const NMpegBands& bands, std::vector<float> limits, bool isFirstVersion)
        : kind(kind)
        , bands(&bands)
        , limits(std::move(limits))
        , isFirstVersion(isFirstVersion)
    {
        if(IsShort())
        {
            for(const NMpegBands::NBand& band : bands.bands)
            {
                const size_t start = band.start - band.window * band.size;
                for(size_t index = 0; index < band.size; index++)
                {
                    this->values[band.start + index] = spectrum[start + index * WINDOWS + band.window];
                }
            }
        }
        else
        {
            this->values = spectrum;
        }
        FindGains();
        // Small steps fit better, but cannot be used for all differences between the bands.
        FindFactors();
        if(HasLargeRange())
        {
            const quint32 bits = Count(0);
            this->step = LARGE_STEP;
            FindFactors();
            if(Count(0) > bits)
            {
                this->step = SMALL_STEP;
                FindFactors();
            }
        }
    }

    // Counts the bits, if all steps are made larger. offset: in quarters of a power of 2
    [[nodiscard]] quint32 Count(int offset)
    {
        Quantize(offset);
        const quint32 bits = this->plan.bits + this->factorBits;
        return bits > MAX_PART_BITS ? TOO_MANY : bits;
    }

    void WriteSide(NMsbBitWriter& out) const
    {
        constexpr unsigned PART_SIZE_BITS = 12;
        constexpr unsigned COUNT_BITS = 9;
        constexpr unsigned GAIN_BITS = 8;
        constexpr unsigned TABLE_BITS = 5;
        out.Write(this->plan.bits + this->factorBits, PART_SIZE_BITS);
        out.Write(static_cast<quint32>(this->plan.pairEnd / 2), COUNT_BITS);
        out.Write(static_cast<quint32>(this->gain), GAIN_BITS);
        out.Write(this->factorCode, this->isFirstVersion ? 4 : 9);
        const bool isSpecial = this->kind != NMpegHybridFilter::LONG;
        out.Write(isSpecial ? 1 : 0, 1);
        if(isSpecial)
        {
            out.Write(this->kind, 2);
            out.Write(0, 1); // not mixed with long blocks
            out.Write(this->plan.tables[0], TABLE_BITS);
            out.Write(this->plan.tables[1], TABLE_BITS);
            for(const int windowGain : this->windowGains)
            {
                out.Write(static_cast<quint32>(windowGain), 3);
            }
        }
        else
        {
            for(const quint8 table : this->plan.tables)
            {
                out.Write(table, TABLE_BITS);
            }
            out.Write(static_cast<quint32>(this->plan.regionBands[0] - 1), 4);
            out.Write(static_cast<quint32>(this->plan.regionBands[1] - this->plan.regionBands[0] - 1), 3);
        }
        if(this->isFirstVersion)
        {
            out.Write(this->isRaised ? 1 : 0, 1);
        }
        out.Write(this->step == LARGE_STEP ? 1 : 0, 1);
        out.Write(this->plan.hasPlainQuads ? 1 : 0, 1);
    }

    void WriteSound(NMsbBitWriter& out) const
    {
        for(size_t band = 0; band < this->factors.size(); band++)
        {
            const quint8 size = IsLowBand(band) ? this->factorSizes.first : this->factorSizes.second;
            if(HasFactor(band) && size > 0)
            {
                out.Write(static_cast<quint32>(this->factors[band]), size);
            }
        }
        size_t index = 0;
        const auto& list = this->bands->bands;
        for(size_t region = 0; region < this->plan.tables.size(); region++)
        {
            const size_t band = region < this->plan.regionBands.size() ? this->plan.regionBands[region] : list.size();
            const size_t end = std::min(this->plan.pairEnd, band < list.size() ? list[band].start : VALUES);
            const size_t table = this->plan.tables[region];
            if(table == 0)
            {
                index = std::max(index, end);
                continue;
            }
            for(; index < end; index += 2)
            {
                WritePair(out, table, this->numbers[index], this->numbers[index + 1]);
            }
        }
        const NPrefixCode& quads = NMpegTables::GetQuads(this->plan.hasPlainQuads);
        for(index = this->plan.pairEnd; index < this->plan.quadEnd; index += 4)
        {
            quint32 quad = 0;
            quint32 signs = 0;
            for(const qint32 number : std::span(this->numbers).subspan(index, 4))
            {
                quad = quad << 1 | (number != 0 ? 1U : 0U);
                signs = number != 0 ? signs << 1 | (number < 0 ? 1U : 0U) : signs;
            }
            const NPrefixCode::NCode& code = quads.GetCode(quad);
            out.Write(code.bits, code.length);
            out.Write(signs, static_cast<unsigned>(std::popcount(quad)));
        }
    }

private:
    static constexpr int FREE = std::numeric_limits<int>::max(); // the band is silent

    [[nodiscard]] bool IsShort() const
    {
        return this->kind == NMpegHybridFilter::SHORT;
    }

    // The highest band has no factor.
    [[nodiscard]] bool HasFactor(size_t band) const
    {
        return band + (IsShort() ? WINDOWS : 1) < this->bands->bands.size();
    }

    // The lower half can have larger factors.
    [[nodiscard]] bool IsLowBand(size_t band) const
    {
        constexpr size_t LOW_LONG = 11;
        constexpr size_t LOW_SHORT = 18;
        return band < (IsShort() ? LOW_SHORT : LOW_LONG);
    }

    [[nodiscard]] int GetMaxFactor(size_t band) const
    {
        constexpr int MAX_LOW = 15;
        constexpr int MAX_HIGH = 7;
        return !HasFactor(band) ? 0 : IsLowBand(band) ? MAX_LOW
                                                      : MAX_HIGH;
    }

    // The largest step for each band that hides its noise
    void FindGains()
    {
        for(size_t index = 0; index < VALUES; index++)
        {
            const float size = std::abs(this->values[index]);
            this->roots[index] = std::sqrt(size * std::sqrt(size));
        }
        for(size_t band = 0; band < this->bands->bands.size(); band++)
        {
            const NMpegBands::NBand& place = this->bands->bands[band];
            float energy = 0;
            float roots = 0;
            float highest = 0;
            for(const float value : std::span(this->values).subspan(place.start, place.size))
            {
                const float size = std::abs(value);
                energy += size * size;
                roots += std::sqrt(size);
                highest = std::max(highest, size);
            }
            this->energies.push_back(energy);
            // The noise of a number grows with the square root of its size.
            constexpr float NOISE = 27.0F / 4;
            constexpr int QUARTERS = 4;
            int wanted = FREE;
            if(energy > this->limits[band])
            {
                const float size = std::min(std::pow(NOISE * this->limits[band] / roots, 2.0F / 3), highest);
                wanted = static_cast<int>(std::floor(QUARTERS * std::log2(size)));
            }
            this->gains.push_back(wanted);
        }
    }

    // True if the largest factors are not enough
    [[nodiscard]] bool HasLargeRange() const
    {
        int highest = -FREE;
        for(size_t band = 0; band < this->gains.size(); band++)
        {
            highest = this->gains[band] == FREE ? highest : std::max(highest, this->gains[band] + this->windowGains[this->bands->bands[band].window] * WINDOW_STEP);
        }
        return highest != -FREE && this->baseGain < highest;
    }

    // Splits these gains into one for all, and a factor for each band.
    void FindFactors()
    {
        const size_t count = this->bands->bands.size();
        this->factors.assign(count, 0);
        this->isRaised = false;
        std::array<int, WINDOWS> windowHighest{ -FREE, -FREE, -FREE };
        for(size_t band = 0; band < count; band++)
        {
            if(this->gains[band] != FREE)
            {
                int& highest = windowHighest[this->bands->bands[band].window];
                highest = std::max(highest, this->gains[band]);
            }
        }
        const int highest = std::ranges::max(windowHighest);
        if(highest == -FREE)
        {
            this->gain = NO_GAIN;
            SetFactorSizes();
            return;
        }
        for(size_t window = 0; window < WINDOWS && IsShort(); window++)
        {
            this->windowGains[window] = windowHighest[window] == -FREE ? 0 : std::min(MAX_WINDOW_GAIN, (highest - windowHighest[window]) / WINDOW_STEP);
        }
        const auto getWanted = [this](size_t band)
        {
            return this->gains[band] + this->windowGains[this->bands->bands[band].window] * WINDOW_STEP;
        };
        int lowest = highest;
        for(size_t band = 0; band < count; band++)
        {
            if(this->gains[band] != FREE && HasFactor(band))
            {
                lowest = std::min(lowest, getWanted(band) + this->step * GetMaxFactor(band));
            }
        }
        this->baseGain = lowest;
        for(size_t band = 0; band < count; band++)
        {
            if(this->gains[band] != FREE && HasFactor(band))
            {
                this->factors[band] = std::clamp((this->baseGain - getWanted(band) + this->step / 2) / this->step, 0, GetMaxFactor(band));
            }
        }
        FindRaise();
        SetFactorSizes();
    }

    // The highest bands often have factors that the standard can add to all of them at once.
    void FindRaise()
    {
        if(IsShort() || !this->isFirstVersion)
        {
            return;
        }
        bool canRaise = true;
        bool isUseful = false;
        for(size_t band = 0; band < this->factors.size(); band++)
        {
            const int raised = NMpegTables::RAISED[band];
            canRaise = canRaise && (this->gains[band] == FREE || this->factors[band] >= raised);
            isUseful = isUseful || (raised > 0 && this->factors[band] >= raised);
        }
        if(canRaise && isUseful)
        {
            this->isRaised = true;
            for(size_t band = 0; band < this->factors.size(); band++)
            {
                this->factors[band] = std::max(0, this->factors[band] - NMpegTables::RAISED[band]);
            }
        }
    }

    void SetFactorSizes()
    {
        std::pair<quint32, quint32> highest{ 0, 0 };
        std::pair<quint32, quint32> counts{ 0, 0 };
        for(size_t band = 0; band < this->factors.size(); band++)
        {
            if(HasFactor(band))
            {
                quint32& high = IsLowBand(band) ? highest.first : highest.second;
                high = std::max(high, static_cast<quint32>(this->factors[band]));
                (IsLowBand(band) ? counts.first : counts.second)++;
            }
        }
        const quint8 low = static_cast<quint8>(std::bit_width(highest.first));
        const quint8 high = static_cast<quint8>(std::bit_width(highest.second));
        if(this->isFirstVersion)
        {
            this->factorBits = TOO_MANY;
            for(quint32 code = 0; code < NMpegTables::FACTOR_BITS.size(); code++)
            {
                const std::pair<quint8, quint8>& sizes = NMpegTables::FACTOR_BITS[code];
                const quint32 bits = counts.first * sizes.first + counts.second * sizes.second;
                if(sizes.first >= low && sizes.second >= high && bits < this->factorBits)
                {
                    this->factorBits = bits;
                    this->factorCode = code;
                    this->factorSizes = sizes;
                }
            }
        }
        else
        {
            this->factorSizes = { low, high };
            this->factorBits = counts.first * low + counts.second * high;
            this->factorCode = ((low * 5U + low) * 4 + high) * 4 + high;
        }
    }

    void Quantize(int offset)
    {
        constexpr float ROUNDING = 0.4054F; // Smaller numbers are more frequent, so less than a half is better.
        constexpr float MAX_NUMBER = 8206;
        constexpr float NOISE_GROWTH = 0.375F; // for each quarter that a step grows
        const float allowed = std::exp2(NOISE_GROWTH * static_cast<float>(offset));
        this->gain = std::clamp(this->baseGain + offset + NO_GAIN, 0, MAX_GAIN);
        float highest = 0;
        for(size_t band = 0; band < this->factors.size(); band++)
        {
            const NMpegBands::NBand& place = this->bands->bands[band];
            const int raised = this->isRaised ? NMpegTables::RAISED[band] : 0;
            const int size = this->gain - NO_GAIN - this->windowGains[place.window] * WINDOW_STEP - this->step * (this->factors[band] + raised);
            constexpr float PART = -3.0F / 16; // a quarter to the power of 3/4, upside down
            const bool isSilent = this->energies[band] <= this->limits[band] * allowed;
            const float factor = isSilent ? 0 : std::exp2(PART * static_cast<float>(size));
            for(size_t index = place.start; index < place.start + place.size; index++)
            {
                const float number = this->roots[index] * factor;
                highest = std::max(highest, number);
                this->numbers[index] = static_cast<qint32>(std::min(number + ROUNDING, MAX_NUMBER));
            }
        }
        if(highest >= MAX_NUMBER)
        {
            this->plan.bits = TOO_MANY;
            return;
        }
        for(size_t index = 0; index < VALUES; index++)
        {
            this->numbers[index] = this->values[index] < 0 ? -this->numbers[index] : this->numbers[index];
        }
        this->plan = NCodeFinder(this->numbers, *this->bands, this->kind != NMpegHybridFilter::LONG).Get();
    }

    static void WritePair(NMsbBitWriter& out, size_t table, qint32 first, qint32 second)
    {
        constexpr quint32 LARGE = 15;
        const unsigned moreBits = NMpegTables::MORE_BITS[table];
        const quint32 firstSize = static_cast<quint32>(std::abs(first));
        const quint32 secondSize = static_cast<quint32>(std::abs(second));
        const NPrefixCode::NCode& code = NMpegTables::GetPairs(table).GetCode(std::min(firstSize, LARGE) << 4 | std::min(secondSize, LARGE));
        out.Write(code.bits, code.length);
        for(const qint32 number : { first, second })
        {
            const quint32 size = static_cast<quint32>(std::abs(number));
            if(size >= LARGE && moreBits > 0)
            {
                out.Write(size - LARGE, moreBits);
            }
            if(size > 0)
            {
                out.Write(number < 0 ? 1 : 0, 1);
            }
        }
    }

    NMpegSplitter::NBlockKind kind;
    const NMpegBands* bands;
    std::vector<float> limits;
    bool isFirstVersion;
    NGranule values{};
    std::array<float, VALUES> roots{}; // to the power of 3/4
    std::vector<float> energies;
    std::vector<int> gains; // for each band, in quarters
    int baseGain = 0;       // in quarters
    int step = SMALL_STEP;
    bool isRaised = false;
    std::array<int, WINDOWS> windowGains{};
    std::vector<int> factors;
    std::pair<quint8, quint8> factorSizes;
    quint32 factorCode = 0;
    quint32 factorBits = 0;

    int gain = NO_GAIN;
    NNumbers numbers{};
    NCodePlan plan;
};

}

// Frames that one thread packs
class NMpegPacker::NRun final
{
public:
    NRun(const NMpegPacker& packer, std::span<const float> samples, quint64 firstFrame, size_t frameCount)
        : packer(&packer)
        , firstFrame(firstFrame)
        , frameCount(frameCount)
        , granulesInFrame(packer.head.GetGranules())
        , channelCount(packer.head.GetChannels())
        , channels(this->channelCount, std::vector<float>(samples.size() / this->channelCount))
    {
        for(size_t index = 0; index < samples.size(); index++)
        {
            this->channels[index % this->channelCount][index / this->channelCount] = samples[index];
        }
        for(const std::vector<float>& channel : this->channels)
        {
            this->splitters.emplace_back(std::span(channel).subspan(VALUES));
        }
        FindKinds();
    }

    [[nodiscard]] std::vector<std::vector<quint8>> Pack()
    {
        std::vector<std::vector<quint8>> frames;
        NMsbBitWriter sound;
        size_t soundSize = 0; // in bytes
        size_t roomSize = 0;  // of all frames so far
        for(size_t index = 0; index < this->frameCount; index++)
        {
            NMpegHead head = this->packer->GetHead(this->firstFrame + index);
            const size_t sideSize = head.GetSideSize();
            const size_t ownRoom = head.GetFrameSize() - NMpegHead::SIZE - sideSize;
            const size_t borrowed = roomSize - soundSize;
            bool isMiddle = false;
            std::vector<NPart> parts = MakeParts(index, isMiddle);
            head.modeDetails = isMiddle ? 2 : 0;
            const size_t used = FitParts(parts, ownRoom, borrowed, GetMaxBorrowed(head, this->frameCount - 1 - index));

            NMsbBitWriter start;
            const std::array<quint8, NMpegHead::SIZE> headBytes = head.Store();
            for(const quint8 byte : headBytes)
            {
                start.Write(byte, 8);
            }
            const bool isFirstVersion = head.version == 1;
            start.Write(static_cast<quint32>(borrowed), isFirstVersion ? 9 : 8);
            start.Write(0, static_cast<unsigned>(isFirstVersion ? (this->channelCount == 1 ? 5 : 3) + 4 * this->channelCount : this->channelCount));
            for(const NPart& part : parts)
            {
                part.WriteSide(start);
                part.WriteSound(sound);
            }
            start.Align();
            sound.Align();
            const std::vector<quint8> bytes = sound.TakeBytes();
            this->stored.insert(this->stored.end(), bytes.begin(), bytes.end());
            this->stored.resize(soundSize + used);
            soundSize += used;
            roomSize += ownRoom;
            frames.push_back(start.TakeBytes());
            this->rooms.push_back(ownRoom);
        }
        // The sound of a frame can start in the ones before it.
        this->stored.resize(roomSize);
        auto pos = this->stored.begin();
        for(size_t index = 0; index < frames.size(); index++)
        {
            const auto end = pos + static_cast<ptrdiff_t>(this->rooms[index]);
            frames[index].insert(frames[index].end(), pos, end);
            pos = end;
        }
        return frames;
    }

private:
    // Where the new samples of a granule start. The blocks also cover the granule before it.
    [[nodiscard]] static size_t GetStart(size_t granule)
    {
        return BEFORE + granule * VALUES;
    }

    void FindKinds()
    {
        constexpr size_t FILTER_DELAY = 224;
        constexpr size_t FIRST_SLOT = 6; // where an attack matters, in both granules
        constexpr size_t LAST_SLOT = 32;
        constexpr size_t SLOT_SIZE = NMpegHead::BAND_COUNT;
        const NAttackFinder finder({ this->channels.begin(), this->channels.end() });
        const size_t count = this->frameCount * this->granulesInFrame;
        std::vector<bool> isShort; // starts with the granule before the first one
        for(size_t granule = 0; granule < count + 2; granule++)
        {
            const size_t start = GetStart(granule) - 2 * VALUES - FILTER_DELAY;
            isShort.push_back(finder.HasAttack(start + FIRST_SLOT * SLOT_SIZE, start + LAST_SLOT * SLOT_SIZE));
        }
        for(size_t granule = 1; granule <= count; granule++)
        {
            const bool isBefore = isShort[granule - 1];
            const bool isNext = isShort[granule + 1];
            this->kinds.push_back(isShort[granule] || (isBefore && isNext) ? NMpegHybridFilter::SHORT : isNext ? NMpegHybridFilter::START
                                                                                                    : isBefore ? NMpegHybridFilter::STOP
                                                                                                               : NMpegHybridFilter::LONG);
        }
    }

    // The limits for each band in the order of the numbers
    [[nodiscard]] std::vector<float> GetLimits(const NGranule& spectrum, bool isShort) const
    {
        if(!isShort)
        {
            std::vector<float> limits = this->packer->longHearing.GetLimits(spectrum);
            return limits;
        }
        std::vector<float> limits(NMpegTables::SHORT_BANDS * WINDOWS);
        for(size_t window = 0; window < WINDOWS; window++)
        {
            std::array<float, SHORT_VALUES> values{};
            for(size_t index = 0; index < values.size(); index++)
            {
                values[index] = spectrum[index * WINDOWS + window];
            }
            const std::vector<float> part = this->packer->shortHearing.GetLimits(values);
            for(size_t band = 0; band < part.size(); band++)
            {
                limits[band * WINDOWS + window] = part[band];
            }
        }
        return limits;
    }

    // How many bits both ways to store two channels need
    [[nodiscard]] static float GetNeed(const NGranule& spectrum, std::span<const float> limits, const NMpegBands& bands, bool isShort)
    {
        float need = 0;
        for(size_t band = 0; band < bands.bands.size(); band++)
        {
            const NMpegBands::NBand& place = bands.bands[band];
            float energy = 0;
            for(size_t index = 0; index < place.size; index++)
            {
                const float value = spectrum[isShort ? place.start - place.window * place.size + index * WINDOWS + place.window : place.start + index];
                energy += value * value;
            }
            need += energy > limits[band] ? static_cast<float>(place.size) * std::log2(energy / limits[band]) : 0;
        }
        return need;
    }

    [[nodiscard]] std::vector<NPart> MakeParts(size_t frame, bool& isMiddle) const
    {
        constexpr float HALF_ROOT = 0.70710678F;
        struct NSpectrum
        {
            NGranule values{};
            std::vector<float> limits;
        };
        const size_t table = this->packer->head.GetTableIndex();
        std::vector<NSpectrum> plain;
        std::vector<NSpectrum> mixed;
        float plainNeed = 0;
        float mixedNeed = 0;
        for(size_t granule = 0; granule < this->granulesInFrame; granule++)
        {
            const size_t number = frame * this->granulesInFrame + granule;
            const NMpegSplitter::NBlockKind kind = this->kinds[number];
            const bool isShort = kind == NMpegHybridFilter::SHORT;
            const NMpegBands& bands = NMpegBands::Get(table, isShort, false);
            const size_t first = plain.size();
            for(const NMpegSplitter& splitter : this->splitters)
            {
                NSpectrum item{ splitter.GetSpectrum(number * NMpegHead::SLOTS_IN_GRANULE, kind), {} };
                std::fill(item.values.begin() + static_cast<ptrdiff_t>(this->packer->limit), item.values.end(), 0.0F);
                item.limits = GetLimits(item.values, isShort);
                plainNeed += GetNeed(item.values, item.limits, bands, isShort);
                plain.push_back(std::move(item));
            }
            if(this->channelCount == 2)
            {
                const NSpectrum& left = plain[first];
                const NSpectrum& right = plain[first + 1];
                NSpectrum middle;
                NSpectrum side;
                for(size_t index = 0; index < VALUES; index++)
                {
                    middle.values[index] = (left.values[index] + right.values[index]) * HALF_ROOT;
                    side.values[index] = (left.values[index] - right.values[index]) * HALF_ROOT;
                }
                // Noise in one of them comes out of both speakers.
                std::ranges::transform(left.limits, right.limits, std::back_inserter(middle.limits), [](float one, float other)
                                       {
                                           return std::min(one, other);
                                       });
                side.limits = middle.limits;
                mixedNeed += GetNeed(middle.values, middle.limits, bands, isShort) + GetNeed(side.values, side.limits, bands, isShort);
                mixed.push_back(std::move(middle));
                mixed.push_back(std::move(side));
            }
        }
        isMiddle = this->channelCount == 2 && mixedNeed < plainNeed;
        std::vector<NPart> parts;
        const std::vector<NSpectrum>& used = isMiddle ? mixed : plain;
        for(size_t index = 0; index < used.size(); index++)
        {
            const NMpegSplitter::NBlockKind kind = this->kinds[frame * this->granulesInFrame + index / this->channelCount];
            parts.emplace_back(used[index].values, kind, NMpegBands::Get(table, kind == NMpegHybridFilter::SHORT, false), used[index].limits, this->packer->head.version == 1);
        }
        return parts;
    }

    // How much room later frames can take. At the end of the run nothing is left.
    [[nodiscard]] static size_t GetMaxBorrowed(const NMpegHead& head, size_t framesLeft)
    {
        constexpr size_t BUFFER_SIZE = 1440; // that the standard asks of decoders, with the frame itself
        constexpr size_t FIRST_MAX = 511;
        constexpr size_t LATER_MAX = 255;
        constexpr size_t SLOPE = 4; // frames
        const size_t most = head.version == 1 ? FIRST_MAX : LATER_MAX;
        const size_t allowed = std::min(most, BUFFER_SIZE - std::min(BUFFER_SIZE, head.GetFrameSize()));
        return allowed * std::min(framesLeft, SLOPE) / SLOPE;
    }

    // Chooses the steps so that the parts fit. Returns the bytes that they take, with some that are not used if there are too many.
    [[nodiscard]] size_t FitParts(std::vector<NPart>& parts, size_t ownRoom, size_t borrowed, size_t maxBorrowed)
    {
        const auto count = [&parts](int offset)
        {
            quint32 bits = 0;
            for(NPart& part : parts)
            {
                bits += part.Count(offset);
            }
            return bits;
        };
        const size_t all = ownRoom + borrowed;
        const size_t least = all - std::min(all, maxBorrowed);
        const size_t most = std::max(least, ownRoom + borrowed * 3 / 5); // Something should be left for the next ones.
        const quint32 wanted = static_cast<quint32>(std::clamp<size_t>((count(0) + 7) / 8, least, most) * 8);
        this->lastOffset = NStepFinder::Find(count, wanted, this->lastOffset);
        const size_t used = (count(this->lastOffset) + 7) / 8;
        return std::max(used, least);
    }

    const NMpegPacker* packer;
    quint64 firstFrame;
    size_t frameCount;
    size_t granulesInFrame;
    size_t channelCount;
    std::vector<std::vector<float>> channels;
    std::vector<NMpegSplitter> splitters;
    std::vector<NMpegSplitter::NBlockKind> kinds;
    int lastOffset = 0;
    std::vector<quint8> stored;
    std::vector<size_t> rooms;
};

NMpegPacker::NMpegPacker(const NMpegHead& head)
    : head(head)
    , longHearing(head.GetRate(), VALUES, HEARING_POWER, GetEdges(head.GetTableIndex(), false))
    , shortHearing(head.GetRate(), SHORT_VALUES, HEARING_POWER, GetEdges(head.GetTableIndex(), true))
{
    const double tone = NHearing::GetHighestTone(static_cast<double>(head.GetBitrate()) / head.GetChannels());
    this->limit = std::min(VALUES, static_cast<size_t>(tone * 2 * VALUES / head.GetRate()));
}

NMpegHead NMpegPacker::GetHead(quint64 frame) const
{
    // The sizes are rounded down. The head says if a byte follows.
    const quint64 bytes = quint64{ this->head.GetCount() } * 1000 / 8 * this->head.GetBitrate();
    const quint32 rate = this->head.GetRate();
    NMpegHead result = this->head;
    result.hasPadding = (frame + 1) * bytes / rate - frame * bytes / rate > bytes / rate;
    return result;
}

std::vector<std::vector<quint8>> NMpegPacker::Pack(std::span<const float> samples, quint64 firstFrame, size_t frameCount) const
{
    std::vector<std::vector<quint8>> frames = NRun(*this, samples, firstFrame, frameCount).Pack();
    return frames;
}

}
