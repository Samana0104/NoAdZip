#include "NAacPacker.h"

#include "NAacStream.h"
#include "NAttackFinder.h"
#include "NCosineTransform.h"
#include "NMsbBitWriter.h"
#include "NSoundSpeakers.h"
#include "NStepFinder.h"

namespace NoAdZip
{

namespace
{

using NTables = NAacTables;
using NSpectrum = std::array<float, NTables::FRAME_SIZE>;

constexpr size_t SIZE = NTables::FRAME_SIZE;
constexpr size_t SHORT_SIZE = NTables::SHORT_SIZE;
constexpr size_t SHORT_COUNT = NTables::SHORT_COUNT;
constexpr size_t FLAT_SIZE = (SIZE - SHORT_SIZE) / 2; // next to the slopes of short windows
constexpr size_t DEEP_SIZE = 12;                      // values of a channel for deep tones
constexpr size_t MAX_CHANNEL_BITS = 6144;             // in a packet
constexpr quint32 TOO_MANY = 1U << 24;                // bits
constexpr int QUARTERS = 4;                           // steps of a factor for a power of 2

[[nodiscard]] std::vector<size_t> GetEdges(size_t rateIndex, bool isShort)
{
    const std::span<const quint16> bands = NTables::GetBands(rateIndex, isShort);
    return { bands.begin(), bands.end() };
}

[[nodiscard]] size_t FindRate(quint32 rate)
{
    const auto found = std::ranges::find(NTables::RATES, rate);
    return static_cast<size_t>(found - NTables::RATES.begin());
}

// A piece of the spectrum with its own factor. For short windows it has the same tones of all windows in a group.
struct NBand
{
    size_t start = 0; // in the order of the packet
    size_t size = 0;
};

// How many bits the numbers of a band take in each book
class NBookCounter final
{
public:
    static constexpr size_t BOOK_COUNT = NTables::LARGE + 1;
    using NCounts = std::array<quint32, BOOK_COUNT>;

    [[nodiscard]] static NCounts Count(std::span<const qint32> numbers)
    {
        static const NLengths LENGTHS = MakeLengths();
        NCounts counts{};
        qint32 highest = 0;
        quint32 signs = 0;
        for(const qint32 number : numbers)
        {
            highest = std::max(highest, std::abs(number));
            signs += number != 0 ? 1U : 0U;
        }
        counts.fill(TOO_MANY);
        counts[NTables::ZERO] = highest == 0 ? 0 : TOO_MANY;
        for(size_t book = 1; book < BOOK_COUNT; book++)
        {
            const NTables::NDigits& digits = NTables::DIGITS[book];
            const qint32 most = digits.lowest < 0 ? -digits.lowest : digits.count - 1;
            if((highest > most && book != NTables::LARGE) || highest * 3 < most - 4)
            {
                continue; // The books for much larger numbers are never better.
            }
            quint32 bits = digits.lowest < 0 ? 0 : signs;
            const size_t count = book < NTables::FIRST_PAIR ? 4 : 2;
            for(size_t index = 0; index < numbers.size(); index += count)
            {
                bits += LENGTHS[book][GetSymbol(book, numbers.data() + index, count)];
            }
            for(size_t index = 0; index < numbers.size() && highest >= MORE; index++)
            {
                const quint32 size = static_cast<quint32>(std::abs(numbers[index]));
                bits += std::abs(numbers[index]) >= MORE ? GetMoreBits(size) : 0;
            }
            counts[book] = bits;
        }
        return counts;
    }

    [[nodiscard]] static quint32 GetSymbol(size_t book, const qint32* numbers, size_t count)
    {
        const NTables::NDigits& digits = NTables::DIGITS[book];
        quint32 symbol = 0;
        for(size_t index = 0; index < count; index++)
        {
            const qint32 digit = digits.lowest < 0 ? numbers[index] - digits.lowest : std::min<qint32>(std::abs(numbers[index]), digits.count - 1);
            symbol = symbol * digits.count + static_cast<quint32>(digit);
        }
        return symbol;
    }

    static constexpr qint32 MAX_NUMBER = 8191;
    static constexpr qint32 MORE = 16; // stands for a number with more bits

    // Of a number that does not fit into the largest book
    [[nodiscard]] static quint32 GetMoreBits(quint32 size)
    {
        constexpr quint32 LEAST = 4;
        const quint32 bits = static_cast<quint32>(std::bit_width(size)) - 1;
        return bits - LEAST + 1 + bits;
    }

private:
    static constexpr size_t MAX_SYMBOLS = 289;
    using NLengths = std::array<std::array<quint8, MAX_SYMBOLS>, BOOK_COUNT>;

    [[nodiscard]] static NLengths MakeLengths()
    {
        NLengths lengths{};
        for(size_t book = 1; book < BOOK_COUNT; book++)
        {
            const size_t digits = NTables::DIGITS[book].count;
            const size_t count = book < NTables::FIRST_PAIR ? digits * digits * digits * digits : digits * digits;
            for(quint32 symbol = 0; symbol < count; symbol++)
            {
                lengths[book][symbol] = NTables::GetBook(book).GetCode(symbol).length;
            }
        }
        return lengths;
    }
};

// One channel in a packet
class NPart final
{
public:
    // values: in the order of the packet. limits: for each band
    NPart(const NSpectrum& values, std::vector<NBand> bands, std::vector<float> limits, size_t groupCount, bool isShort)
        : values(values)
        , bands(std::move(bands))
        , limits(std::move(limits))
        , groupCount(groupCount)
        , isShort(isShort)
    {
        for(size_t index = 0; index < SIZE; index++)
        {
            const float size = std::abs(this->values[index]);
            this->roots[index] = std::sqrt(size * std::sqrt(size));
        }
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            float energy = 0;
            float sum = 0;
            float highest = 0;
            for(const float value : std::span(this->values).subspan(this->bands[band].start, this->bands[band].size))
            {
                const float size = std::abs(value);
                energy += size * size;
                sum += std::sqrt(size);
                highest = std::max(highest, size);
            }
            // The largest step that hides its noise. The noise of a number grows with the square root of its size.
            constexpr float NOISE = 27.0F / 4;
            const float size = energy > 0 ? std::min(std::pow(NOISE * this->limits[band] / sum, 2.0F / 3), highest) : 1;
            this->steps.push_back(static_cast<int>(std::floor(QUARTERS * std::log2(size))));
            this->energies.push_back(energy);
        }
        // Two factors next to each other can only have this distance.
        int highest = std::numeric_limits<int>::min() / 2;
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            highest = this->energies[band] > 0 ? std::max(highest, this->steps[band]) : highest;
        }
        for(int& step : this->steps)
        {
            step = std::max(step, highest - NTables::FACTOR_ZERO);
        }
        // A change of the factor needs more bits than a narrow band gains by it.
        constexpr size_t BAND_WEIGHT = 48;
        for(size_t band = 1; band < this->bands.size(); band++)
        {
            const size_t distance = static_cast<size_t>(std::abs(this->steps[band] - this->steps[band - 1]));
            this->steps[band] = distance * distance * this->bands[band].size <= BAND_WEIGHT ? this->steps[band - 1] : this->steps[band];
        }
    }

    // Counts the bits, if all steps are made larger. offset: in quarters of a power of 2
    [[nodiscard]] quint32 Count(int offset)
    {
        Quantize(offset);
        if(!this->canStore)
        {
            return TOO_MANY;
        }
        FindBooks();
        const quint32 bits = HEAD_BITS + this->bookBits + FindFactors();
        return bits > MAX_CHANNEL_BITS ? TOO_MANY : bits;
    }

    // writeLayout: writes what stands behind the first factor, if the channel is not a part of a pair
    template <typename TWrite>
    void Write(NMsbBitWriter& out, const TWrite& writeLayout) const
    {
        out.Write(static_cast<quint32>(this->firstFactor), 8);
        writeLayout(out);
        const unsigned sizeBits = this->isShort ? 3 : 5;
        const quint32 more = (1U << sizeBits) - 1;
        for(const NSection& section : this->sections)
        {
            out.Write(section.book, 4);
            quint32 size = section.size;
            for(; size >= more; size -= more)
            {
                out.Write(more, sizeBits);
            }
            out.Write(size, sizeBits);
        }
        int last = this->firstFactor;
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            if(this->books[band] != NTables::ZERO)
            {
                const NPrefixCode::NCode& code = NTables::GetFactorBook().GetCode(static_cast<quint32>(this->factors[band] - last + NTables::FACTOR_ZERO));
                out.Write(code.bits, code.length);
                last = this->factors[band];
            }
        }
        out.Write(0, 3); // no single high values, no filters, and no gain control
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            if(this->books[band] != NTables::ZERO)
            {
                WriteNumbers(out, this->books[band], std::span(this->numbers).subspan(this->bands[band].start, this->bands[band].size));
            }
        }
    }

private:
    static constexpr quint32 HEAD_BITS = 8 + 3; // the first factor and the flags

    struct NSection
    {
        quint8 book = 0;
        quint32 size = 0; // in bands
    };

    void Quantize(int offset)
    {
        constexpr float ROUNDING = 0.4054F;    // Smaller numbers are more frequent, so less than a half is better.
        constexpr float NOISE_GROWTH = 0.375F; // for each quarter that a step grows
        constexpr float PART = -3.0F / 16;     // a quarter to the power of 3/4, upside down
        const float allowed = std::exp2(NOISE_GROWTH * static_cast<float>(offset));
        const int base = this->isShort ? SHORT_BASE : LONG_BASE;
        this->canStore = true;
        this->counts.resize(this->bands.size());
        this->factors.assign(this->bands.size(), 0);
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            const NBand& place = this->bands[band];
            const std::span<qint32> part = std::span(this->numbers).subspan(place.start, place.size);
            if(this->energies[band] <= this->limits[band] * allowed)
            {
                std::ranges::fill(part, 0);
                this->counts[band] = NBookCounter::Count(part);
                continue;
            }
            const int step = std::clamp(this->steps[band] + offset, -base, MAX_FACTOR - base);
            const float factor = std::exp2(PART * static_cast<float>(step));
            bool isEmpty = true;
            for(size_t index = 0; index < part.size(); index++)
            {
                const float number = this->roots[place.start + index] * factor + ROUNDING;
                this->canStore = this->canStore && number < NBookCounter::MAX_NUMBER;
                const qint32 whole = static_cast<qint32>(std::min<float>(number, NBookCounter::MAX_NUMBER));
                part[index] = this->values[place.start + index] < 0 ? -whole : whole;
                isEmpty = isEmpty && whole == 0;
            }
            this->counts[band] = NBookCounter::Count(part);
            this->factors[band] = isEmpty ? 0 : step + base;
        }
    }

    // Divides the bands of each group into sections with the same book.
    void FindBooks()
    {
        constexpr size_t BOOK_COUNT = NBookCounter::BOOK_COUNT;
        constexpr quint32 BOOK_BITS = 4;
        const quint32 sizeBits = this->isShort ? 3 : 5;
        const quint32 more = (1U << sizeBits) - 1;
        const size_t count = this->bands.size() / this->groupCount;
        struct NState
        {
            quint32 bits = 0;
            quint32 size = 0; // of its last section
        };
        this->sections.clear();
        this->books.assign(this->bands.size(), 0);
        this->bookBits = 0;
        std::vector<std::array<quint8, BOOK_COUNT>> before(count); // the book of the band before, for each book of this one
        for(size_t first = 0; first < this->bands.size(); first += count)
        {
            std::array<NState, BOOK_COUNT> states{};
            quint32 best = 0;
            quint8 bestBook = 0;
            for(size_t band = 0; band < count; band++)
            {
                const NBookCounter::NCounts& counts = this->counts[first + band];
                quint32 nextBest = TOO_MANY;
                quint8 nextBook = 0;
                const quint32 startBits = best + BOOK_BITS + sizeBits;
                for(size_t book = 0; book < BOOK_COUNT; book++)
                {
                    NState& state = states[book];
                    const quint32 stayBits = state.bits + (state.size + 1 == more ? sizeBits : 0);
                    const bool isStart = band == 0 || startBits < stayBits;
                    const quint32 size = isStart ? 1 : (state.size + 1) % more;
                    // Silent bands also need a factor if their book is not 0.
                    const quint32 own = counts[book] + (book != NTables::ZERO && counts[NTables::ZERO] == 0 ? 1 : 0);
                    state = { std::min(TOO_MANY, (isStart ? startBits : stayBits) + own), size };
                    before[band][book] = isStart ? bestBook : static_cast<quint8>(book);
                    if(state.bits < nextBest)
                    {
                        nextBest = state.bits;
                        nextBook = static_cast<quint8>(book);
                    }
                }
                best = nextBest;
                bestBook = nextBook;
            }
            quint8 book = bestBook;
            for(size_t band = count; band > 0; band--)
            {
                this->books[first + band - 1] = book;
                book = before[band - 1][book];
            }
            for(size_t band = 0; band < count; band++)
            {
                const quint8 used = this->books[first + band];
                if(band == 0 || used != this->books[first + band - 1])
                {
                    this->sections.push_back({ used, 0 });
                    this->bookBits += BOOK_BITS + sizeBits;
                }
                NSection& section = this->sections.back();
                section.size++;
                this->bookBits += section.size % more == 0 ? sizeBits : 0;
                this->bookBits += this->counts[first + band][used];
            }
        }
    }

    // Sets the factors of silent bands. Returns the bits of all.
    [[nodiscard]] quint32 FindFactors()
    {
        const auto isSilent = [this](size_t band)
        {
            return this->counts[band][NTables::ZERO] == 0;
        };
        quint32 bits = 0;
        int last = 0;
        for(size_t band = 0; band < this->bands.size() && last == 0; band++)
        {
            last = isSilent(band) ? 0 : this->factors[band];
        }
        this->firstFactor = last;
        for(size_t band = 0; band < this->bands.size(); band++)
        {
            if(this->books[band] == NTables::ZERO)
            {
                continue;
            }
            int& factor = this->factors[band];
            factor = isSilent(band) ? last : factor;
            bits += NTables::GetFactorBook().GetCode(static_cast<quint32>(factor - last + NTables::FACTOR_ZERO)).length;
            last = factor;
        }
        return bits;
    }

    static void WriteNumbers(NMsbBitWriter& out, quint8 book, std::span<const qint32> numbers)
    {
        const NTables::NDigits& digits = NTables::DIGITS[book];
        const NPrefixCode& codes = NTables::GetBook(book);
        const size_t count = book < NTables::FIRST_PAIR ? 4 : 2;
        for(size_t index = 0; index < numbers.size(); index += count)
        {
            const NPrefixCode::NCode& code = codes.GetCode(NBookCounter::GetSymbol(book, numbers.data() + index, count));
            out.Write(code.bits, code.length);
            for(const qint32 number : numbers.subspan(index, count))
            {
                if(digits.lowest == 0 && number != 0)
                {
                    out.Write(number < 0 ? 1 : 0, 1);
                }
            }
            for(const qint32 number : numbers.subspan(index, count))
            {
                const quint32 size = static_cast<quint32>(std::abs(number));
                if(book == NTables::LARGE && std::abs(number) >= NBookCounter::MORE)
                {
                    const unsigned bits = static_cast<unsigned>(std::bit_width(size)) - 1;
                    const unsigned ones = NBookCounter::GetMoreBits(size) - bits;
                    out.Write((1U << ones) - 2, ones);
                    out.Write(size - (1U << bits), bits);
                }
            }
        }
    }

    static constexpr int MAX_FACTOR = 255;
    // The factor for a step of 1. In the packets the loudest wave is 32768, and the spectrum has another scale than here.
    static constexpr int LONG_BASE = 100 + 102;
    static constexpr int SHORT_BASE = 100 + 90;

    NSpectrum values;
    NSpectrum roots{}; // to the power of 3/4
    std::vector<NBand> bands;
    std::vector<float> limits;
    size_t groupCount;
    bool isShort;
    std::vector<float> energies;
    std::vector<int> steps; // for each band, in quarters

    bool canStore = true;
    std::array<qint32, SIZE> numbers{};
    std::vector<NBookCounter::NCounts> counts;
    std::vector<int> factors;
    int firstFactor = 0;
    std::vector<quint8> books;
    std::vector<NSection> sections;
    quint32 bookBits = 0;
};

// One or two channels that are packed together
struct NElement
{
    NAacSetup::NElement kind = NAacSetup::SINGLE;
    quint8 number = 0;
    NAacLayout layout;
    std::vector<bool> isMixed; // bands that are stored as middle and side
    std::vector<NPart> parts;

    [[nodiscard]] quint32 GetHeadBits() const
    {
        constexpr quint32 PAIR_BITS = 1 + 2;
        const bool isSome = HasMixed(true) && HasMixed(false);
        return 3 + 4 + (this->layout.IsShort() ? SHORT_LAYOUT_BITS : LONG_LAYOUT_BITS) + (this->parts.size() == 2 ? PAIR_BITS : 0) + (isSome ? static_cast<quint32>(this->isMixed.size()) : 0);
    }

    void Write(NMsbBitWriter& out) const
    {
        constexpr quint32 SOME = 1;
        constexpr quint32 ALL = 2;
        out.Write(this->kind, 3);
        out.Write(this->number, 4);
        const auto writeLayout = [this](NMsbBitWriter& writer)
        {
            WriteLayout(writer);
        };
        if(this->parts.size() == 1)
        {
            this->parts.front().Write(out, writeLayout);
            return;
        }
        out.Write(1, 1); // the same layout
        writeLayout(out);
        const quint32 mixed = !HasMixed(true) ? 0 : HasMixed(false) ? SOME
                                                                    : ALL;
        out.Write(mixed, 2);
        for(size_t band = 0; band < this->isMixed.size() && mixed == SOME; band++)
        {
            out.Write(this->isMixed[band] ? 1 : 0, 1);
        }
        for(const NPart& part : this->parts)
        {
            part.Write(out, []([[maybe_unused]] NMsbBitWriter& writer)
                       {
                       });
        }
    }

private:
    static constexpr quint32 SHORT_LAYOUT_BITS = 1 + 2 + 1 + 4 + 7;
    static constexpr quint32 LONG_LAYOUT_BITS = 1 + 2 + 1 + 6 + 1;

    [[nodiscard]] bool HasMixed(bool isOn) const
    {
        return std::ranges::find(this->isMixed, isOn) != this->isMixed.end();
    }

    void WriteLayout(NMsbBitWriter& out) const
    {
        out.Write(0, 1);
        out.Write(this->layout.sequence, 2);
        out.Write(this->layout.isKaiser ? 1 : 0, 1);
        if(this->layout.IsShort())
        {
            out.Write(static_cast<quint32>(this->layout.bandCount), 4);
            for(size_t group = 0; group < this->layout.groups.size(); group++)
            {
                for(quint8 window = group == 0 ? 1 : 0; window < this->layout.groups[group]; window++)
                {
                    out.Write(window == 0 ? 0 : 1, 1);
                }
            }
        }
        else
        {
            out.Write(static_cast<quint32>(this->layout.bandCount), 6);
            out.Write(0, 1); // no prediction
        }
    }
};

}

// Packets that one thread packs
class NAacPacker::NRun final
{
public:
    NRun(const NAacPacker& packer, std::span<const float> samples, size_t frameCount)
        : packer(&packer)
        , frameCount(frameCount)
    {
        const size_t size = samples.size() / packer.channelCount;
        for(const std::optional<size_t>& source : packer.layout.sources)
        {
            std::vector<float>& channel = this->channels.emplace_back(size);
            for(size_t index = 0; index < size && source; index++)
            {
                channel[index] = samples[index * packer.channelCount + *source];
            }
        }
        for(const NAacSetup::NPlace& place : packer.layout.setup.places)
        {
            this->sequences.push_back(FindSequences(place));
        }
    }

    [[nodiscard]] std::vector<std::vector<quint8>> Pack()
    {
        constexpr quint32 END_BITS = 3;
        constexpr size_t SLOPE = 4;            // packets until the end of the run
        constexpr size_t MAX_SIZE = 8191 - 16; // in bytes, so that a file with heads can hold it
        const size_t frameBits = this->packer->frameBits;
        const size_t maxBits = std::min(MAX_CHANNEL_BITS * this->channels.size(), MAX_SIZE * 8);
        const size_t maxSaved = maxBits - std::min(maxBits, frameBits);
        std::vector<std::vector<quint8>> packets;
        size_t saved = 0; // bits that the packets before did not need
        for(size_t frame = 0; frame < this->frameCount; frame++)
        {
            std::vector<NElement> elements;
            quint32 headBits = END_BITS;
            for(size_t place = 0; place < this->sequences.size(); place++)
            {
                elements.push_back(MakeElement(place, frame, elements));
                headBits += elements.back().GetHeadBits();
            }
            const auto count = [&elements, headBits](int offset)
            {
                quint32 bits = headBits;
                for(NElement& element : elements)
                {
                    for(NPart& part : element.parts)
                    {
                        bits = std::min(TOO_MANY, bits + part.Count(offset));
                    }
                }
                return bits;
            };
            const size_t all = std::min(frameBits + saved, maxBits);
            const size_t canSave = maxSaved * std::min(this->frameCount - 1 - frame, SLOPE) / SLOPE;
            const size_t least = frameBits + saved - std::min(frameBits + saved, canSave);
            const size_t most = std::max(std::min(least, all), std::min(all, frameBits + saved * 3 / 5)); // Something should be left for the next ones.
            const quint32 wanted = static_cast<quint32>(std::clamp<size_t>(count(0), std::min(least, most), most));
            this->lastOffset = NStepFinder::Find(count, wanted, this->lastOffset);
            const size_t used = count(this->lastOffset);
            saved = std::min(maxSaved, frameBits + saved - std::min(frameBits + saved, used));

            NMsbBitWriter out;
            for(const NElement& element : elements)
            {
                element.Write(out);
            }
            out.Write(NAacSetup::END, END_BITS);
            out.Align();
            packets.push_back(out.TakeBytes());
        }
        return packets;
    }

private:
    [[nodiscard]] static size_t GetChannelCount(const NAacSetup::NPlace& place)
    {
        return place.element == NAacSetup::PAIR ? 2 : 1;
    }

    // Where the block of a packet starts. It reaches back by a packet.
    [[nodiscard]] static size_t GetStart(size_t frame)
    {
        return BEFORE - SIZE + frame * SIZE;
    }

    [[nodiscard]] std::vector<NAacLayout::NSequence> FindSequences(const NAacSetup::NPlace& place) const
    {
        std::vector<std::span<const float>> sound;
        for(size_t channel = 0; channel < GetChannelCount(place); channel++)
        {
            sound.emplace_back(this->channels[place.channels[channel]]);
        }
        const NAttackFinder finder(sound);
        const auto hasAttack = [&finder, &place](size_t start)
        {
            return place.element != NAacSetup::DEEP && finder.HasAttack(start + FLAT_SIZE, start + SIZE + FLAT_SIZE + SHORT_SIZE);
        };
        std::vector<NAacLayout::NSequence> found;
        for(size_t frame = 0; frame < this->frameCount; frame++)
        {
            const size_t start = GetStart(frame);
            const bool isBefore = hasAttack(start - SIZE);
            const bool isNext = hasAttack(start + SIZE);
            const bool isShort = hasAttack(start) || (isBefore && isNext);
            found.push_back(isShort ? NAacLayout::SHORT : isNext ? NAacLayout::START
                                                      : isBefore ? NAacLayout::STOP
                                                                 : NAacLayout::LONG);
        }
        return found;
    }

    // The spectrum of a block, where the squares add up to the mean square of the sound
    [[nodiscard]] NSpectrum MakeSpectrum(std::span<const float> sound, NAacLayout::NSequence sequence) const
    {
        static const NCosineTransform LONG(SIZE);
        static const NCosineTransform SHORT(SHORT_SIZE);
        constexpr float SCALE = std::numbers::sqrt2_v<float> / SIZE;
        constexpr float SHORT_SCALE = std::numbers::sqrt2_v<float> / SHORT_SIZE;
        const std::span<const float> slope = NTables::GetWindow(false, false);
        const std::span<const float> shortSlope = NTables::GetWindow(true, false);
        NSpectrum spectrum{};
        if(sequence == NAacLayout::SHORT)
        {
            for(size_t window = 0; window < SHORT_COUNT; window++)
            {
                std::array<float, 2 * SHORT_SIZE> block{};
                const std::span<const float> part = sound.subspan(FLAT_SIZE + window * SHORT_SIZE, block.size());
                for(size_t index = 0; index < SHORT_SIZE; index++)
                {
                    block[index] = part[index] * shortSlope[index] * SHORT_SCALE;
                    block[SHORT_SIZE + index] = part[SHORT_SIZE + index] * shortSlope[SHORT_SIZE - 1 - index] * SHORT_SCALE;
                }
                SHORT.Split(block, std::span(spectrum).subspan(window * SHORT_SIZE, SHORT_SIZE));
            }
            return spectrum;
        }
        const auto getSlope = [slope, shortSlope](size_t index, bool isSteep)
        {
            const float steep = index < FLAT_SIZE ? 0 : index < FLAT_SIZE + SHORT_SIZE ? shortSlope[index - FLAT_SIZE]
                                                                                       : 1;
            return isSteep ? steep : slope[index];
        };
        std::array<float, 2 * SIZE> block{};
        for(size_t index = 0; index < SIZE; index++)
        {
            block[index] = sound[index] * getSlope(index, sequence == NAacLayout::STOP) * SCALE;
            block[SIZE + index] = sound[SIZE + index] * getSlope(SIZE - 1 - index, sequence == NAacLayout::START) * SCALE;
        }
        LONG.Split(block, spectrum);
        return spectrum;
    }

    // Puts short windows of a similar loudness together.
    static void FindGroups(const std::vector<NSpectrum>& spectra, NAacLayout& layout)
    {
        constexpr float MAX_GROWTH = 3;
        constexpr float QUIET = 1e-9F;
        constexpr size_t FIRST = 4; // The lowest tones hardly change.
        layout.groups.clear();
        float last = 0;
        for(size_t window = 0; window < SHORT_COUNT; window++)
        {
            float energy = QUIET;
            for(const NSpectrum& spectrum : spectra)
            {
                for(size_t index = FIRST; index < SHORT_SIZE; index++)
                {
                    const float value = spectrum[window * SHORT_SIZE + index];
                    energy += value * value;
                }
            }
            if(window > 0 && energy < last * MAX_GROWTH && energy * MAX_GROWTH > last)
            {
                const float count = layout.groups.back();
                last = (last * count + energy) / (count + 1);
                layout.groups.back()++;
            }
            else
            {
                layout.groups.push_back(1);
                last = energy;
            }
        }
    }

    // The limits for each band of each group
    [[nodiscard]] std::vector<float> GetLimits(const NSpectrum& spectrum, const NAacLayout& layout) const
    {
        if(!layout.IsShort())
        {
            std::vector<float> limits = this->packer->longHearing.GetLimits(spectrum);
            return limits;
        }
        std::vector<float> limits;
        size_t window = 0;
        for(const quint8 count : layout.groups)
        {
            std::vector<float> sums(this->packer->shortHearing.GetEdges().size() - 1);
            for(size_t end = window + count; window < end; window++)
            {
                const std::vector<float> part = this->packer->shortHearing.GetLimits(std::span(spectrum).subspan(window * SHORT_SIZE, SHORT_SIZE));
                std::ranges::transform(sums, part, sums.begin(), std::plus());
            }
            limits.insert(limits.end(), sums.begin(), sums.end());
        }
        return limits;
    }

    // Sorts the values by their bands, and returns these.
    [[nodiscard]] static std::vector<NBand> Sort(NSpectrum& spectrum, const NAacLayout& layout, std::span<const quint16> edges)
    {
        std::vector<NBand> bands;
        const NSpectrum old = spectrum;
        size_t pos = 0;
        size_t window = 0;
        for(const quint8 count : layout.groups)
        {
            const size_t groupStart = window * SHORT_SIZE;
            pos = groupStart;
            for(size_t band = 0; band + 1 < edges.size(); band++)
            {
                const size_t size = edges[band + 1] - edges[band];
                bands.push_back({ pos, size * count });
                for(size_t index = 0; index < count; index++, pos += size)
                {
                    std::copy_n(old.begin() + static_cast<ptrdiff_t>(groupStart + index * SHORT_SIZE + edges[band]), size, spectrum.begin() + static_cast<ptrdiff_t>(pos));
                }
            }
            window += count;
        }
        return bands;
    }

    [[nodiscard]] static float GetNeed(const NSpectrum& spectrum, const NBand& band, float limit)
    {
        float energy = 0;
        for(const float value : std::span(spectrum).subspan(band.start, band.size))
        {
            energy += value * value;
        }
        return energy > limit ? static_cast<float>(band.size) * std::log2(energy / limit) : 0;
    }

    [[nodiscard]] NElement MakeElement(size_t placeIndex, size_t frame, const std::vector<NElement>& before) const
    {
        const NAacSetup::NPlace& place = this->packer->layout.setup.places[placeIndex];
        NElement element;
        element.kind = place.element;
        element.number = static_cast<quint8>(std::ranges::count(before, place.element, &NElement::kind));
        element.layout.sequence = this->sequences[placeIndex][frame];
        const bool isShort = element.layout.IsShort();
        const std::span<const quint16> edges = NTables::GetBands(this->packer->rateIndex, isShort);
        const size_t limit = place.element == NAacSetup::DEEP ? DEEP_SIZE : isShort ? this->packer->shortLimit
                                                                                    : this->packer->limit;
        std::vector<NSpectrum> spectra;
        for(size_t channel = 0; channel < GetChannelCount(place); channel++)
        {
            const std::span<const float> sound = std::span(this->channels[place.channels[channel]]).subspan(GetStart(frame), 2 * SIZE);
            NSpectrum& spectrum = spectra.emplace_back(MakeSpectrum(sound, element.layout.sequence));
            for(size_t index = 0; index < SIZE; index++)
            {
                spectrum[index] = index % (isShort ? SHORT_SIZE : SIZE) < limit ? spectrum[index] : 0;
            }
        }
        if(isShort)
        {
            FindGroups(spectra, element.layout);
        }
        std::vector<std::vector<float>> limits;
        std::vector<NBand> bands;
        for(NSpectrum& spectrum : spectra)
        {
            limits.push_back(GetLimits(spectrum, element.layout));
            bands = Sort(spectrum, element.layout, edges);
        }
        if(spectra.size() == 2)
        {
            Mix(element, spectra, limits, bands);
        }

        // The highest bands are silent, so they are not stored.
        const size_t allCount = edges.size() - 1;
        element.layout.bandCount = static_cast<size_t>(std::ranges::upper_bound(edges, limit - 1) - edges.begin());
        element.layout.bandCount = std::min(element.layout.bandCount, allCount);
        const auto keep = [&element, allCount](auto& list)
        {
            auto index = size_t{ 0 };
            std::remove_cvref_t<decltype(list)> kept;
            for(const auto& item : list)
            {
                if(index++ % allCount < element.layout.bandCount)
                {
                    kept.push_back(item);
                }
            }
            list = std::move(kept);
        };
        keep(bands);
        keep(element.isMixed);
        for(size_t channel = 0; channel < spectra.size(); channel++)
        {
            keep(limits[channel]);
            element.parts.emplace_back(spectra[channel], bands, std::move(limits[channel]), element.layout.groups.size(), isShort);
        }
        return element;
    }

    // Turns left and right into middle and side, for the bands where these need fewer bits.
    static void Mix(NElement& element, std::vector<NSpectrum>& spectra, std::vector<std::vector<float>>& limits, const std::vector<NBand>& bands)
    {
        NSpectrum middle;
        NSpectrum side;
        for(size_t index = 0; index < SIZE; index++)
        {
            middle[index] = (spectra[0][index] + spectra[1][index]) / 2;
            side[index] = (spectra[0][index] - spectra[1][index]) / 2;
        }
        for(size_t band = 0; band < bands.size(); band++)
        {
            // The noise of both comes out of both speakers.
            const float limit = std::min(limits[0][band], limits[1][band]) / 2;
            const NBand& place = bands[band];
            const bool isMixed = GetNeed(middle, place, limit) + GetNeed(side, place, limit) < GetNeed(spectra[0], place, limits[0][band]) + GetNeed(spectra[1], place, limits[1][band]);
            element.isMixed.push_back(isMixed);
            if(isMixed)
            {
                std::copy_n(middle.begin() + static_cast<ptrdiff_t>(place.start), place.size, spectra[0].begin() + static_cast<ptrdiff_t>(place.start));
                std::copy_n(side.begin() + static_cast<ptrdiff_t>(place.start), place.size, spectra[1].begin() + static_cast<ptrdiff_t>(place.start));
                limits[0][band] = limit;
                limits[1][band] = limit;
            }
        }
    }

    const NAacPacker* packer;
    size_t frameCount;
    std::vector<std::vector<float>> channels;                  // in the order of the layout
    std::vector<std::vector<NAacLayout::NSequence>> sequences; // for each element
    int lastOffset = 0;
};

std::optional<NAacPacker::NLayout> NAacPacker::FindLayout(quint32 speakers, quint8 maxNumber)
{
    static constexpr std::array<quint8, 9> NUMBERS{ 1, 2, 3, 4, 5, 6, 11, 12, 7 }; // 7 stands for 12 in files that have no higher number
    constexpr std::array<std::pair<quint32, quint32>, 2> SIDES{ { { NSoundSpeakers::BACK_LEFT, NSoundSpeakers::SIDE_LEFT }, { NSoundSpeakers::BACK_RIGHT, NSoundSpeakers::SIDE_RIGHT } } };
    const auto getSource = [speakers, SIDES](quint32 speaker) -> std::optional<size_t>
    {
        // Two speakers behind the listener can be called back or side.
        for(const auto& [back, side] : SIDES)
        {
            speaker = speaker == back && (speakers & back) == 0 ? side : speaker;
        }
        return (speakers & speaker) != 0 ? std::optional(static_cast<size_t>(std::popcount(speakers & (speaker - 1)))) : std::nullopt;
    };
    for(const quint8 number : NUMBERS)
    {
        NLayout layout;
        layout.number = number;
        layout.setup.SetLayout(number);
        std::vector<bool> isUsed(static_cast<size_t>(std::popcount(speakers)));
        for(quint32 rest = layout.setup.speakers; rest != 0 && number <= maxNumber; rest &= rest - 1)
        {
            const std::optional<size_t> source = getSource(rest & (~rest + 1));
            const bool isFree = source && !isUsed[*source];
            layout.sources.push_back(isFree ? source : std::nullopt);
            if(isFree)
            {
                isUsed[*source] = true;
            }
        }
        if(!isUsed.empty() && std::ranges::find(isUsed, false) == isUsed.end())
        {
            return layout;
        }
    }
    return std::nullopt;
}

NAacPacker::NAacPacker(NLayout layout, quint32 rate, size_t channelCount, quint32 bitrate)
    : layout(std::move(layout))
    , rateIndex(FindRate(rate))
    , channelCount(channelCount)
    , frameBits(std::min<size_t>(static_cast<size_t>(quint64{ bitrate } * 1000 * FRAME_SIZE / rate), MAX_CHANNEL_BITS * this->layout.sources.size()))
    , limit(0)
    , shortLimit(0)
    , longHearing(rate, SIZE, 1, GetEdges(this->rateIndex, false))
    , shortHearing(rate, SHORT_SIZE, 1, GetEdges(this->rateIndex, true))
{
    constexpr double GAIN = 1.25; // This codec needs fewer bits than MP3.
    size_t voiceCount = 0;
    for(const NAacSetup::NPlace& place : this->layout.setup.places)
    {
        voiceCount += place.element == NAacSetup::DEEP ? 0 : place.element == NAacSetup::PAIR ? 2
                                                                                              : 1;
    }
    const double tone = NHearing::GetHighestTone(bitrate * GAIN / static_cast<double>(std::max<size_t>(voiceCount, 1)));
    this->shortLimit = std::min(SHORT_SIZE, static_cast<size_t>(tone * 2 * SHORT_SIZE / rate) + 1);
    this->limit = std::min(SIZE, static_cast<size_t>(tone * 2 * SIZE / rate));
}

std::vector<std::vector<quint8>> NAacPacker::Pack(std::span<const float> samples, size_t frameCount) const
{
    std::vector<std::vector<quint8>> packets = NRun(*this, samples, frameCount).Pack();
    return packets;
}

QByteArray NAacPacker::MakeSetup() const
{
    NMsbBitWriter out;
    out.Write(NAacSetup::LOW, 5);
    out.Write(static_cast<quint32>(this->rateIndex), 4);
    out.Write(this->layout.number, 4);
    out.Write(0, 3);
    out.Align();
    const std::vector<quint8> bytes = out.TakeBytes();
    return { reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()) };
}

}
