#include "NVorbisBooks.h"

#include "NHearing.h"
#include "NVorbisBook.h"

namespace NoAdZip
{

namespace
{

constexpr size_t GROUP_SIZE = 4; // points in a part of the curve

[[nodiscard]] quint32 Reverse(quint32 value)
{
    quint32 result = 0;
    for(int bit = 0; bit < 32; bit++)
    {
        result = result << 1 | (value >> bit & 1);
    }
    return result;
}

// The best lengths of codes, if the symbols are as frequent as their weights
[[nodiscard]] std::vector<quint8> MakeLengths(const std::vector<double>& weights)
{
    constexpr int MAX_LENGTH = 32;
    struct NNode
    {
        double weight = 0;
        size_t index = 0;

        [[nodiscard]] bool operator<(const NNode& other) const
        {
            return std::tie(this->weight, this->index) > std::tie(other.weight, other.index);
        }
    };
    const double smallest = std::accumulate(weights.begin(), weights.end(), 0.0) * std::exp2(-MAX_LENGTH / 2); // so that no code is too long
    std::vector<size_t> parents(weights.size() * 2 - 1);
    std::vector<NNode> heap;
    for(size_t index = 0; index < weights.size(); index++)
    {
        heap.push_back({ std::max(weights[index], smallest), index });
    }
    std::make_heap(heap.begin(), heap.end());
    const auto take = [&heap]
    {
        std::pop_heap(heap.begin(), heap.end());
        const NNode node = heap.back();
        heap.pop_back();
        return node;
    };
    for(size_t next = weights.size(); heap.size() > 1; next++)
    {
        const NNode first = take();
        const NNode second = take();
        parents[first.index] = next;
        parents[second.index] = next;
        heap.push_back({ first.weight + second.weight, next });
        std::push_heap(heap.begin(), heap.end());
    }
    std::vector<quint8> depths(parents.size());
    for(size_t index = parents.size() - 1; index > 0; index--)
    {
        depths[index - 1] = depths[parents[index - 1]] + 1;
    }
    depths.resize(weights.size());
    return depths;
}

void SetCodes(NVorbisBooks::NBook& book, const std::vector<double>& weights)
{
    book.lengths = MakeLengths(weights);
    book.codes = NVorbisBook::MakeCodes(book.lengths);
    std::ranges::transform(book.codes, book.codes.begin(), Reverse);
}

constexpr size_t FIRST_BOOK = 2; // the first one for values
constexpr int MIDDLE = 31;       // steps of the books for large values
constexpr int COARSE = MIDDLE * MIDDLE;

// How often numbers of each size are found in music
struct NShape
{
    size_t size = 1; // numbers in a code
    int step = 1;
    std::vector<double> weights; // of 0, 1, 2, ...
};

// Which books store a part of the spectrum, and how often that happens
struct NUse
{
    std::vector<size_t> books;
    double weight = 0;
    double loudness = 0; // of the values, as a power of 2
};

[[nodiscard]] const std::vector<NShape>& GetShapes()
{
    static const std::vector<NShape> SHAPES{
        { 4, 1, { 1, 0.0437 } },
        { 4, 1, { 1, 0.1 } },
        { 4, 1, { 1, 0.31 } },
        { 4, 1, { 1, 0.0531, 0.0255 } },
        { 4, 1, { 1, 0.4, 0.0758 } },
        { 2, 1, { 1, 0.14, 0.0261, 0.0111, 0.0039 } },
        { 2, 1, { 1, 0.839, 0.348, 0.112, 0.0301 } },
        { 2, 1, { 1, 0.353, 0.124, 0.0515, 0.0202, 0.0108, 0.00517, 0.00285 } },
        { 2, 1, { 1, 0.716, 0.641, 0.388, 0.147, 0.0616, 0.0175, 0.00565 } },
        { 2, 1, { 1, 0.0872, 0.0205, 0.0105, 0.00723, 0.00723, 0.00614, 0.00413, 0.00399, 0.00284, 0.00257, 0.00175, 0.00161, 0.000926, 0.000926, 0.000848 } },
        { 2, 1, { 1, 0.807, 0.486, 0.29, 0.19, 0.118, 0.0737, 0.0459, 0.0301, 0.0202, 0.0129, 0.009, 0.00677, 0.00487, 0.00354, 0.00249 } },
        { 2, 1, { 1, 0.164, 0.0569, 0.0288, 0.0175, 0.0121, 0.00936, 0.00793, 0.00793, 0.00659, 0.00627, 0.00561, 0.00561, 0.00483, 0.00483, 0.00483 } },
        { 2, 1, { 1, 0.336, 0.2, 0.135, 0.106, 0.0835, 0.0667, 0.0541, 0.0458, 0.041, 0.0367, 0.0343, 0.031, 0.0308, 0.0296, 0.0296 } },
        { 4, MIDDLE, { 1, 0.0305 } },
        { 2, MIDDLE, { 1, 0.0378, 0.0184, 0.00616, 0.00255 } },
        { 1, MIDDLE, { 1, 0.0612, 0.0198, 0.0104, 0.00731, 0.00731, 0.0061, 0.00403, 0.00266, 0.00167, 0.00153, 0.00131, 0.000674, 0.000591, 0.000453, 0.000426 } },
        { 1, COARSE, { 1, 0.0161, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002, 0.0002 } },
    };
    return SHAPES;
}

[[nodiscard]] const std::vector<NUse>& GetUses()
{
    static const std::vector<NUse> USES{
        { {}, 1, -4.3 },
        { { 0 }, 0.256, -3.0 },
        { { 1 }, 0.163, -2.3 },
        { { 2 }, 0.0689, -1.2 },
        { { 3 }, 0.0825, -2.0 },
        { { 4 }, 0.119, -0.7 },
        { { 5 }, 0.118, -1.2 },
        { { 6 }, 0.0813, 0.1 },
        { { 7 }, 0.124, -0.1 },
        { { 8 }, 0.0437, 0.8 },
        { { 9 }, 0.0965, -0.6 },
        { { 10 }, 0.098, 1.2 },
        { { 11 }, 0.0333, 0.6 },
        { { 13, 11 }, 0.1, 1.1 },
        { { 13, 12 }, 0.0731, 2.2 },
        { { 14, 12 }, 0.121, 2.8 },
        { { 15, 12 }, 0.102, 4.3 },
        { { 16, 15, 12 }, 0.00355, 5.0 },
    };
    return USES;
}

[[nodiscard]] NVorbisBooks::NBook MakeBook(const NShape& shape)
{
    NVorbisBooks::NBook book;
    book.size = shape.size;
    book.highest = static_cast<int>(shape.weights.size()) - 1;
    book.step = shape.step;
    const size_t digits = static_cast<size_t>(book.highest) * 2 + 1;
    size_t count = 1;
    for(size_t place = 0; place < book.size; place++)
    {
        count *= digits;
    }
    std::vector<double> weights;
    for(size_t entry = 0; entry < count; entry++)
    {
        double weight = 1;
        size_t rest = entry;
        for(size_t place = 0; place < book.size; place++)
        {
            weight *= shape.weights[static_cast<size_t>(std::abs(static_cast<int>(rest % digits) - book.highest))];
            rest /= digits;
        }
        weights.push_back(weight);
    }
    SetCodes(book, weights);
    return book;
}

[[nodiscard]] NVorbisBooks::NBook MakeKindBook()
{
    constexpr double FALL = 0.4; // how much less often two neighbors have such a difference in loudness
    const std::vector<NUse>& uses = GetUses();
    NVorbisBooks::NBook book;
    book.size = 2;
    book.highest = static_cast<int>(uses.size()) - 1;
    book.isCount = true;
    std::vector<double> weights;
    for(const NUse& first : uses)
    {
        for(const NUse& second : uses)
        {
            weights.push_back(first.weight * second.weight * std::pow(FALL, std::abs(first.loudness - second.loudness)));
        }
    }
    SetCodes(book, weights);
    return book;
}

[[nodiscard]] NVorbisBooks::NBook MakePointBook()
{
    constexpr double FALL = 0.91;
    constexpr double ZERO = 7;
    constexpr double NEVER = 0.001; // for points that are so close to their lines that they get a 0
    NVorbisBooks::NBook book;
    book.highest = NVorbisLines::MAX_HEIGHT_COUNT / NVorbisBooks::HEIGHT_STEP - 1;
    book.isCount = true;
    std::vector<double> weights;
    for(int number = 0; number <= book.highest; number++)
    {
        weights.push_back(number == 0 ? ZERO : number <= 2 * NVorbisBooks::TOLERANCE ? NEVER
                                                                                     : std::pow(FALL, number));
    }
    SetCodes(book, weights);
    return book;
}

[[nodiscard]] const std::vector<NVorbisBooks::NBook>& GetBooks()
{
    static const std::vector<NVorbisBooks::NBook> BOOKS = []
    {
        std::vector<NVorbisBooks::NBook> books{ MakeKindBook(), MakePointBook() };
        for(const NShape& shape : GetShapes())
        {
            books.push_back(MakeBook(shape));
        }
        return books;
    }();
    return BOOKS;
}

// The bands of the ear, as places in a spectrum. The first and the last place are always there.
[[nodiscard]] std::vector<size_t> MakePlaces(quint32 rate, size_t valueCount, double width, size_t minSize)
{
    std::vector<size_t> places{ 0 };
    double last = 0;
    for(size_t index = minSize; index + minSize < valueCount; index++)
    {
        const double bark = NHearing::GetBark(static_cast<double>(index) * rate / 2 / static_cast<double>(valueCount));
        if(bark >= last + width && index >= places.back() + minSize)
        {
            places.push_back(index);
            last = bark;
        }
    }
    places.push_back(valueCount);
    return places;
}

// Sorts the points so that the ones in the middle of a wide range come first. Then the ones behind them are close to their lines.
[[nodiscard]] std::vector<size_t> SortPoints(const std::vector<size_t>& places)
{
    std::vector<size_t> sorted{ places.front(), places.back() };
    std::deque<std::pair<size_t, size_t>> ranges{ { 0, places.size() - 1 } };
    while(!ranges.empty())
    {
        const auto [first, last] = ranges.front();
        ranges.pop_front();
        const size_t middle = (first + last) / 2;
        if(middle > first)
        {
            sorted.push_back(places[middle]);
            ranges.emplace_back(first, middle);
            ranges.emplace_back(middle, last);
        }
    }
    return sorted;
}

[[nodiscard]] NVorbisBooks::NSize MakeSize(quint32 rate, size_t blockSize, double width, size_t minSize, size_t partSize)
{
    return { blockSize, partSize, NVorbisLines(SortPoints(MakePlaces(rate, blockSize / 2, width, minSize)), NVorbisBooks::HEIGHT_STEP) };
}

// The way in which Vorbis stores the lowest value and the step of a book
[[nodiscard]] quint32 PackFloat(int value)
{
    constexpr quint32 EXPONENT = 788U << 21;
    constexpr quint32 SIGN = 1U << 31;
    return EXPONENT | static_cast<quint32>(std::abs(value)) | (value < 0 ? SIGN : 0);
}

void WriteBook(NLsbBitWriter& out, const NVorbisBooks::NBook& book)
{
    constexpr quint32 MARK = 0x564342;
    out.Write(MARK, 24);
    out.Write(static_cast<quint32>(book.size), 16);
    out.Write(static_cast<quint32>(book.lengths.size()), 24);
    out.Write(0, 2); // Neither is the list sorted, nor does it have holes.
    for(const quint8 length : book.lengths)
    {
        out.Write(length - 1U, 5);
    }
    if(book.isCount)
    {
        out.Write(0, 4);
        return;
    }
    const quint32 count = static_cast<quint32>(book.highest) * 2 + 1;
    const unsigned bits = static_cast<unsigned>(std::bit_width(count - 1));
    out.Write(1, 4);
    out.Write(PackFloat(-book.highest * book.step), 32);
    out.Write(PackFloat(book.step), 32);
    out.Write(bits - 1, 4);
    out.Write(0, 1);
    for(quint32 value = 0; value < count; value++)
    {
        out.Write(value, bits);
    }
}

void WriteMark(NLsbBitWriter& out, quint8 kind)
{
    out.Write(kind, 8);
    for(const char letter : { 'v', 'o', 'r', 'b', 'i', 's' })
    {
        out.Write(static_cast<quint8>(letter), 8);
    }
}

}

size_t NVorbisBooks::NBook::GetEntry(const int* numbers) const
{
    if(this->isCount)
    {
        size_t entry = 0;
        for(size_t place = 0; place < this->size; place++)
        {
            entry = entry * (static_cast<size_t>(this->highest) + 1) + static_cast<size_t>(numbers[place]);
        }
        return entry;
    }
    size_t entry = 0;
    const size_t digits = static_cast<size_t>(this->highest) * 2 + 1;
    for(size_t place = this->size; place > 0; place--)
    {
        entry = entry * digits + static_cast<size_t>(numbers[place - 1] + this->highest);
    }
    return entry;
}

void NVorbisBooks::NBook::Write(NLsbBitWriter& out, size_t entry) const
{
    out.Write(this->codes[entry], this->lengths[entry]);
}

NVorbisBooks::NVorbisBooks(quint32 rate, unsigned channels)
    : rate(rate)
    , channels(channels)
{
    static const std::array<std::vector<std::pair<size_t, size_t>>, 9> PAIRS{ { {}, {}, { { 0, 1 } }, { { 0, 2 } }, { { 0, 1 }, { 2, 3 } }, { { 0, 2 }, { 3, 4 } }, { { 0, 2 }, { 3, 4 } }, { { 0, 2 }, { 3, 4 } }, { { 0, 2 }, { 3, 4 }, { 5, 6 } } } };
    this->pairs = channels < PAIRS.size() ? PAIRS[channels] : std::vector<std::pair<size_t, size_t>>();
    // A long block should take about 46 ms.
    constexpr size_t USUAL_SIZE = 2048;
    constexpr quint32 LOW_RATE = 26000;
    constexpr quint32 HIGH_RATE = 64000;
    const size_t longSize = rate < LOW_RATE / 2 ? USUAL_SIZE / 4 : rate < LOW_RATE ? USUAL_SIZE / 2
                                                               : rate <= HIGH_RATE ? USUAL_SIZE
                                                                                   : USUAL_SIZE * 2;
    constexpr double SHORT_WIDTH = 1.8; // bark between two points
    constexpr double LONG_TONE_WIDTH = 0.7;
    this->sizes.push_back(MakeSize(rate, longSize / SHORT_COUNT, SHORT_WIDTH, 2, 16));
    this->sizes.push_back(MakeSize(rate, longSize, LONG_TONE_WIDTH, 4, 32));
}

const NVorbisBooks::NSize& NVorbisBooks::GetSize(bool isLong) const
{
    return this->sizes[isLong ? 1 : 0];
}

const NVorbisBooks::NBook& NVorbisBooks::GetBook(size_t index) const
{
    return GetBooks()[index];
}

const std::vector<NVorbisBooks::NKind>& NVorbisBooks::GetKinds()
{
    static const std::vector<NKind> KINDS = []
    {
        std::vector<NKind> kinds;
        for(const NUse& use : GetUses())
        {
            NKind& kind = kinds.emplace_back();
            kind.bits = static_cast<quint32>(std::lrint(-std::log2(use.weight)));
            for(const size_t index : use.books)
            {
                const NShape& shape = GetShapes()[index];
                kind.highest += (static_cast<int>(shape.weights.size()) - 1) * shape.step;
                kind.books.push_back(FIRST_BOOK + index);
            }
        }
        return kinds;
    }();
    return KINDS;
}

const std::vector<std::pair<size_t, size_t>>& NVorbisBooks::GetPairs() const
{
    return this->pairs;
}

size_t NVorbisBooks::GetMode(bool isLong, size_t mixed)
{
    return mixed * 2 + (isLong ? 1 : 0);
}

size_t NVorbisBooks::GetModeCount() const
{
    return size_t{ 2 } << this->pairs.size();
}

unsigned NVorbisBooks::GetModeBits() const
{
    return static_cast<unsigned>(std::bit_width(GetModeCount() - 1));
}

std::vector<quint8> NVorbisBooks::MakeHead(quint32 bitrate) const
{
    NLsbBitWriter out;
    WriteMark(out, 1);
    out.Write(0, 32);
    out.Write(this->channels, 8);
    out.Write(this->rate, 32);
    out.Write(0, 32);
    out.Write(bitrate, 32);
    out.Write(0, 32);
    for(const NSize& size : this->sizes)
    {
        out.Write(static_cast<quint32>(std::countr_zero(size.blockSize)), 4);
    }
    out.Write(1, 1);
    out.Align();
    return std::move(out.GetBytes());
}

std::vector<quint8> NVorbisBooks::MakeSetup() const
{
    constexpr quint8 MARK = 5;
    NLsbBitWriter out;
    WriteMark(out, MARK);
    const std::vector<NBook>& books = GetBooks();
    out.Write(static_cast<quint32>(books.size()) - 1, 8);
    for(const NBook& book : books)
    {
        WriteBook(out, book);
    }
    out.Write(0, 6);
    out.Write(0, 16);
    const quint32 sizeCount = static_cast<quint32>(this->sizes.size());
    out.Write(sizeCount - 1, 6);
    for(const NSize& size : this->sizes)
    {
        WriteFloor(out, size);
    }
    out.Write(sizeCount - 1, 6);
    for(const NSize& size : this->sizes)
    {
        WriteResidue(out, size);
    }
    // One mapping for each mode
    const quint32 modeCount = static_cast<quint32>(GetModeCount());
    const unsigned channelBits = static_cast<unsigned>(std::bit_width(this->channels - 1));
    out.Write(modeCount - 1, 6);
    for(quint32 mode = 0; mode < modeCount; mode++)
    {
        const quint32 mixed = mode / sizeCount;
        out.Write(0, 16);
        out.Write(0, 1); // one way for all channels
        out.Write(mixed != 0 ? 1 : 0, 1);
        if(mixed != 0)
        {
            out.Write(static_cast<quint32>(std::popcount(mixed)) - 1, 8);
            for(size_t pair = 0; pair < this->pairs.size(); pair++)
            {
                if((mixed >> pair & 1) != 0)
                {
                    out.Write(static_cast<quint32>(this->pairs[pair].first), channelBits);
                    out.Write(static_cast<quint32>(this->pairs[pair].second), channelBits);
                }
            }
        }
        out.Write(0, 2);
        out.Write(0, 8);
        out.Write(mode % sizeCount, 8);
        out.Write(mode % sizeCount, 8);
    }
    out.Write(modeCount - 1, 6);
    for(quint32 mode = 0; mode < modeCount; mode++)
    {
        out.Write(mode % sizeCount, 1);
        out.Write(0, 32);
        out.Write(mode, 8);
    }
    out.Write(1, 1);
    out.Align();
    return std::move(out.GetBytes());
}

void NVorbisBooks::WriteFloor(NLsbBitWriter& out, const NSize& size) const
{
    const std::vector<size_t>& places = size.lines.GetPlaces();
    const size_t pointCount = places.size() - 2; // without the first two
    const size_t rest = pointCount % GROUP_SIZE;
    const size_t groupCount = pointCount / GROUP_SIZE;
    out.Write(1, 16);
    out.Write(static_cast<quint32>(groupCount + (rest > 0 ? 1 : 0)), 5);
    for(size_t group = 0; group < groupCount; group++)
    {
        out.Write(0, 4);
    }
    if(rest > 0)
    {
        out.Write(1, 4);
    }
    for(const size_t count : { GROUP_SIZE, rest })
    {
        if(count > 0)
        {
            out.Write(static_cast<quint32>(count) - 1, 3);
            out.Write(0, 2); // All points use the same book.
            out.Write(static_cast<quint32>(POINT_BOOK) + 1, 8);
        }
    }
    const unsigned placeBits = static_cast<unsigned>(std::countr_zero(places[1]));
    out.Write(HEIGHT_STEP - 1, 2);
    out.Write(placeBits, 4);
    for(const size_t place : std::span(places).subspan(2))
    {
        out.Write(static_cast<quint32>(place), placeBits);
    }
}

void NVorbisBooks::WriteResidue(NLsbBitWriter& out, const NSize& size)
{
    constexpr unsigned LOW_BITS = 3;
    const std::vector<NKind>& kinds = GetKinds();
    out.Write(1, 16); // The values of a part stay together.
    out.Write(0, 24);
    out.Write(static_cast<quint32>(size.blockSize / 2), 24);
    out.Write(static_cast<quint32>(size.partSize) - 1, 24);
    out.Write(static_cast<quint32>(kinds.size()) - 1, 6);
    out.Write(KIND_BOOK, 8);
    for(const NKind& kind : kinds)
    {
        out.Write((1U << kind.books.size()) - 1, LOW_BITS);
        out.Write(0, 1);
    }
    for(const NKind& kind : kinds)
    {
        for(const size_t book : kind.books)
        {
            out.Write(static_cast<quint32>(book), 8);
        }
    }
}

}
