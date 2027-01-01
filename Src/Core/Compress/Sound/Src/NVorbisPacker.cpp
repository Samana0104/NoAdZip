#include "NVorbisPacker.h"

#include "NAttackFinder.h"
#include "NCosineTransform.h"
#include "NStepFinder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 TOO_MANY = 1U << 30; // bits

// The points of a spectrum, sorted
[[nodiscard]] std::vector<size_t> GetSorted(const NVorbisLines& lines)
{
    std::vector<size_t> places = lines.GetPlaces();
    std::ranges::sort(places);
    return places;
}

// A band around each point
[[nodiscard]] std::vector<size_t> GetEdges(const NVorbisLines& lines)
{
    const std::vector<size_t> places = GetSorted(lines);
    std::vector<size_t> edges{ 0 };
    for(size_t index = 1; index < places.size(); index++)
    {
        edges.push_back((places[index - 1] + places[index] + 1) / 2);
    }
    edges.push_back(places.back());
    return edges;
}

// The numbers of one channel in a block
struct NPart
{
    std::vector<float> spectrum;
    std::vector<float> heights; // of the points, which say how large the steps between the numbers are
};

// The same for a growth of the steps
struct NNumbers
{
    std::vector<int> points;
    std::vector<int> values;
    std::vector<int> kinds; // of the parts of the values
    bool isSilent = true;
    bool isEmpty = true; // The values are not stored.
};

// Everything that a packet says
struct NPlan
{
    std::vector<NNumbers> channels;
    size_t mixed = 0; // a bit for each pair of channels that is stored as a size and a difference
    quint32 bits = 0;
};

// A block with the sound of all channels
class NBlock final
{
public:
    NBlock(const NVorbisBooks& books, std::vector<NPart> parts, bool isLong, bool isLastLong, bool isNextLong)
        : books(&books)
        , size(&books.GetSize(isLong))
        , parts(std::move(parts))
        , isLong(isLong)
        , isLastLong(isLastLong)
        , isNextLong(isNextLong)
    {
    }

    // How many bits it needs if the steps grow by this
    [[nodiscard]] quint32 Count(int growth) const
    {
        constexpr quint32 BITS_OF_FILE = 12; // what a packet needs around it
        const NPlan plan = MakePlan(growth);
        return plan.bits + BITS_OF_FILE;
    }

    [[nodiscard]] std::vector<quint8> Write(int growth) const
    {
        const NPlan plan = MakePlan(growth);
        NLsbBitWriter out;
        out.Write(0, 1);
        out.Write(static_cast<quint32>(NVorbisBooks::GetMode(this->isLong, plan.mixed)), this->books->GetModeBits());
        if(this->isLong)
        {
            out.Write(this->isLastLong ? 1 : 0, 1);
            out.Write(this->isNextLong ? 1 : 0, 1);
        }
        for(const NNumbers& numbers : plan.channels)
        {
            out.Write(numbers.isSilent ? 0 : 1, 1);
            if(numbers.isSilent)
            {
                continue;
            }
            for(const int point : std::span(numbers.points).first(2))
            {
                out.Write(static_cast<quint32>(point), this->size->lines.GetHeightBits());
            }
            const NVorbisBooks::NBook& book = this->books->GetBook(NVorbisBooks::POINT_BOOK);
            for(const int point : std::span(numbers.points).subspan(2))
            {
                book.Write(out, static_cast<size_t>(point));
            }
        }
        WriteValues(out, plan.channels);
        out.Align();
        return std::move(out.GetBytes());
    }

private:
    [[nodiscard]] NPlan MakePlan(int growth) const
    {
        NPlan plan;
        plan.channels = MakeNumbers(growth);
        std::vector<quint32> valueBits;
        for(NNumbers& numbers : plan.channels)
        {
            plan.bits += 1;
            if(!numbers.isSilent)
            {
                plan.bits += 2 * this->size->lines.GetHeightBits();
                const NVorbisBooks::NBook& book = this->books->GetBook(NVorbisBooks::POINT_BOOK);
                for(const int point : std::span(numbers.points).subspan(2))
                {
                    plan.bits += book.lengths[static_cast<size_t>(point)];
                }
            }
            numbers.isEmpty = numbers.isSilent;
            valueBits.push_back(numbers.isEmpty ? 0 : FindKinds(numbers));
        }
        const std::vector<std::pair<size_t, size_t>>& pairs = this->books->GetPairs();
        for(size_t index = 0; index < pairs.size(); index++)
        {
            NNumbers& first = plan.channels[pairs[index].first];
            NNumbers& second = plan.channels[pairs[index].second];
            if(first.isEmpty || second.isEmpty)
            {
                continue;
            }
            NNumbers size = first;
            NNumbers difference = second;
            for(size_t value = 0; value < size.values.size(); value++)
            {
                Mix(size.values[value], difference.values[value]);
            }
            const quint32 bits = FindKinds(size) + FindKinds(difference);
            if(bits < valueBits[pairs[index].first] + valueBits[pairs[index].second])
            {
                plan.mixed |= size_t{ 1 } << index;
                valueBits[pairs[index].first] = bits;
                valueBits[pairs[index].second] = 0;
                first = std::move(size);
                second = std::move(difference);
            }
        }
        plan.bits += std::accumulate(valueBits.begin(), valueBits.end(), 0U);
        return plan;
    }

    [[nodiscard]] std::vector<NNumbers> MakeNumbers(int growth) const
    {
        constexpr float ROUND = 0.4F;             // A bit below one half, because smaller numbers need fewer bits.
        constexpr int HIGHEST = 15 * 31 * 31 / 2; // The difference of two channels can be twice as large.
        const NVorbisLines& lines = this->size->lines;
        std::vector<NNumbers> channels;
        std::vector<float> curve(this->size->blockSize / 2);
        for(const NPart& part : this->parts)
        {
            NNumbers& numbers = channels.emplace_back();
            std::vector<int> heights;
            for(const float height : part.heights)
            {
                constexpr float GROWTH = 0.5F; // heights for each step
                heights.push_back(std::clamp(static_cast<int>(std::lrint(height + static_cast<float>(growth) * GROWTH)), 0, lines.GetHeightCount() - 1));
            }
            numbers.points = lines.FindNumbers(heights, NVorbisBooks::TOLERANCE);
            lines.Draw(numbers.points, curve);
            numbers.values.resize(curve.size());
            for(size_t index = 0; index < curve.size(); index++)
            {
                const float value = part.spectrum[index];
                const int number = static_cast<int>(std::min(std::abs(value) / curve[index] + ROUND, static_cast<float>(HIGHEST)));
                numbers.values[index] = value < 0 ? -number : number;
                numbers.isSilent = numbers.isSilent && number == 0;
            }
        }
        return channels;
    }

    // Turns two values into the larger one and the difference.
    static void Mix(int& first, int& second)
    {
        const bool isFirst = std::abs(first) > std::abs(second);
        const int larger = isFirst ? first : second;
        const int difference = (larger > 0) ? first - second : second - first;
        first = larger;
        second = difference;
    }

    // Finds the best way to store each part, and returns how many bits all of them need.
    [[nodiscard]] quint32 FindKinds(NNumbers& numbers) const
    {
        const std::vector<NVorbisBooks::NKind>& kinds = NVorbisBooks::GetKinds();
        const std::vector<int>& values = numbers.values;
        quint32 bits = 0;
        numbers.kinds.clear();
        for(size_t start = 0; start < values.size(); start += this->size->partSize)
        {
            const std::span<const int> part = std::span(values).subspan(start, this->size->partSize);
            int highest = 0;
            for(const int value : part)
            {
                highest = std::max(highest, std::abs(value));
            }
            size_t best = 0;
            quint32 fewest = highest == 0 ? 0 : TOO_MANY;
            quint32 fewestWithName = TOO_MANY;
            for(size_t kind = 1; kind < kinds.size() && highest > 0; kind++)
            {
                if(kinds[kind].highest >= highest)
                {
                    const quint32 needed = CountPart(part, kinds[kind]);
                    if(needed + kinds[kind].bits < fewestWithName)
                    {
                        best = kind;
                        fewest = needed;
                        fewestWithName = needed + kinds[kind].bits;
                    }
                }
            }
            bits += fewest;
            numbers.kinds.push_back(static_cast<int>(best));
        }
        const NVorbisBooks::NBook& book = this->books->GetBook(NVorbisBooks::KIND_BOOK);
        for(size_t index = 0; index < numbers.kinds.size(); index += book.size)
        {
            bits += book.lengths[book.GetEntry(&numbers.kinds[index])];
        }
        return bits;
    }

    // Calls a function with the book and the entry for each code of one pass, and leaves the rest of the values for the next one.
    template <typename TUse>
    void UseBook(std::span<int> values, size_t bookIndex, const TUse& use) const
    {
        const NVorbisBooks::NBook& book = this->books->GetBook(bookIndex);
        std::array<int, 4> numbers{};
        for(size_t start = 0; start < values.size(); start += book.size)
        {
            for(size_t place = 0; place < book.size; place++)
            {
                int& value = values[start + place];
                const int number = book.step == 1 ? value : (value + (value < 0 ? -book.step : book.step) / 2) / book.step;
                numbers[place] = number;
                value -= number * book.step;
            }
            use(book, book.GetEntry(numbers.data()));
        }
    }

    [[nodiscard]] quint32 CountPart(std::span<const int> values, const NVorbisBooks::NKind& kind) const
    {
        constexpr size_t MAX_SIZE = 32;
        std::array<int, MAX_SIZE> rest{};
        std::ranges::copy(values, rest.begin());
        quint32 bits = 0;
        for(const size_t book : kind.books)
        {
            UseBook(std::span(rest).first(values.size()), book, [&bits](const NVorbisBooks::NBook& used, size_t entry)
                    {
                        bits += used.lengths[entry];
                    });
        }
        return bits;
    }

    void WriteValues(NLsbBitWriter& out, std::vector<NNumbers> channels) const
    {
        size_t passCount = 1;
        for(const NNumbers& numbers : channels)
        {
            for(const int kind : numbers.kinds)
            {
                passCount = std::max(passCount, NVorbisBooks::GetKinds()[static_cast<size_t>(kind)].books.size());
            }
        }
        const NVorbisBooks::NBook& kindBook = this->books->GetBook(NVorbisBooks::KIND_BOOK);
        const size_t partCount = this->size->blockSize / 2 / this->size->partSize;
        for(size_t pass = 0; pass < passCount; pass++)
        {
            for(size_t part = 0; part < partCount; part++)
            {
                for(const NNumbers& numbers : channels)
                {
                    if(!numbers.isEmpty && pass == 0 && part % kindBook.size == 0)
                    {
                        kindBook.Write(out, kindBook.GetEntry(&numbers.kinds[part]));
                    }
                }
                for(NNumbers& numbers : channels)
                {
                    if(numbers.isEmpty)
                    {
                        continue;
                    }
                    const std::vector<size_t>& books = NVorbisBooks::GetKinds()[static_cast<size_t>(numbers.kinds[part])].books;
                    if(pass < books.size())
                    {
                        UseBook(std::span(numbers.values).subspan(part * this->size->partSize, this->size->partSize), books[pass], [&out](const NVorbisBooks::NBook& used, size_t entry)
                                {
                                    used.Write(out, entry);
                                });
                    }
                }
            }
        }
    }

    const NVorbisBooks* books;
    const NVorbisBooks::NSize* size;
    std::vector<NPart> parts;
    bool isLong;
    bool isLastLong;
    bool isNextLong;
};

}

// Packs some frames
class NVorbisPacker::NRun final
{
public:
    NRun(const NVorbisPacker& packer, std::span<const float> samples, quint64 firstFrame, size_t frameCount)
        : packer(&packer)
        , firstFrame(firstFrame)
        , frameCount(frameCount)
    {
        const size_t channelCount = packer.order.size();
        const size_t size = samples.size() / channelCount;
        this->channels.assign(channelCount, std::vector<float>(size));
        for(size_t source = 0; source < channelCount; source++)
        {
            std::vector<float>& channel = this->channels[packer.order[source]];
            for(size_t index = 0; index < size; index++)
            {
                channel[index] = samples[index * channelCount + source];
            }
        }
    }

    [[nodiscard]] std::vector<std::vector<quint8>> Pack() const
    {
        constexpr int LOWEST_GROWTH = -32; // Nobody hears the noise of even smaller steps.
        const std::vector<NBlock> blocks = MakeBlocks();
        const auto count = [&blocks](int growth)
        {
            quint64 bits = 0;
            for(const NBlock& block : blocks)
            {
                bits += block.Count(growth);
            }
            return static_cast<quint32>(std::min<quint64>(bits, TOO_MANY));
        };
        const quint32 wanted = static_cast<quint32>(std::min<double>(this->packer->frameBits * static_cast<double>(this->frameCount), TOO_MANY - 1));
        const int growth = std::max(LOWEST_GROWTH, NStepFinder::Find(count, wanted, 0));
        std::vector<std::vector<quint8>> packets;
        for(const NBlock& block : blocks)
        {
            packets.push_back(block.Write(growth));
        }
        return packets;
    }

private:
    [[nodiscard]] std::vector<NBlock> MakeBlocks() const
    {
        const size_t size = this->packer->GetFrameSize();
        const size_t shortSize = size / NVorbisBooks::SHORT_COUNT;
        const size_t flatSize = (size - shortSize) / 2; // next to the slopes of short blocks
        const std::vector<std::span<const float>> sound(this->channels.begin(), this->channels.end());
        const NAttackFinder finder(sound);
        // place: the number of a frame, where 1 is the first one of this run. Its blocks start at so many frames in the samples.
        const auto isLong = [&, this](size_t place)
        {
            const size_t start = place * size;
            return this->firstFrame + place <= 1 || !finder.HasAttack(start + flatSize, start + size + flatSize + shortSize);
        };
        std::vector<NBlock> blocks;
        for(size_t place = 1; place <= this->frameCount; place++)
        {
            const size_t start = place * size;
            if(isLong(place))
            {
                const bool isLastLong = isLong(place - 1);
                const bool isNextLong = isLong(place + 1);
                blocks.emplace_back(this->packer->books, MakeParts(start, true, isLastLong, isNextLong), true, isLastLong, isNextLong);
                continue;
            }
            for(size_t block = 0; block < NVorbisBooks::SHORT_COUNT; block++)
            {
                blocks.emplace_back(this->packer->books, MakeParts(start + flatSize + block * shortSize, false, false, false), false, false, false);
            }
        }
        return blocks;
    }

    [[nodiscard]] std::vector<NPart> MakeParts(size_t start, bool isLong, bool isLastLong, bool isNextLong) const
    {
        const NScale& scale = this->packer->scales[isLong ? 1 : 0];
        const NVorbisLines& lines = scale.size->lines;
        std::vector<NPart> parts;
        for(const std::vector<float>& channel : this->channels)
        {
            NPart& part = parts.emplace_back();
            part.spectrum = MakeSpectrum(std::span(channel).subspan(start, scale.size->blockSize), isLastLong, isNextLong);
            std::fill(part.spectrum.begin() + static_cast<ptrdiff_t>(scale.limit), part.spectrum.end(), 0.0F);
            const std::vector<float> limits = scale.hearing.GetLimits(part.spectrum);
            const std::vector<size_t>& edges = scale.hearing.GetEdges();
            for(const size_t band : scale.bands)
            {
                // The square of the noise is a 12th of the square of the steps.
                constexpr float NOISE = 12;
                constexpr float LOWEST = 1e-7F;
                constexpr float HEIGHTS = 256.0F / 7; // for each power of 10
                const float limit = limits[band] / static_cast<float>(edges[band + 1] - edges[band]);
                const float step = std::max(LOWEST, std::sqrt(NOISE * limit));
                part.heights.push_back((std::log10(step / LOWEST) * HEIGHTS - 1) / NVorbisBooks::HEIGHT_STEP);
            }
        }
        // Two channels with the same steps have more values in common.
        for(const auto& [first, second] : this->packer->books.GetPairs())
        {
            for(size_t point = 0; point < lines.GetPlaces().size(); point++)
            {
                constexpr float CLOSE = 4;
                float& one = parts[first].heights[point];
                float& other = parts[second].heights[point];
                if(std::abs(one - other) <= CLOSE)
                {
                    one = std::midpoint(one, other);
                    other = one;
                }
            }
        }
        return parts;
    }

    // Returns what the decoder needs to make these samples again.
    [[nodiscard]] std::vector<float> MakeSpectrum(std::span<const float> sound, bool isLastLong, bool isNextLong) const
    {
        const size_t size = sound.size() / 2;
        const NCosineTransform& transform = *this->packer->transforms[size == this->packer->GetFrameSize() ? 1 : 0];
        const size_t shortSize = this->packer->GetFrameSize() / NVorbisBooks::SHORT_COUNT;
        const float scale = 2 / static_cast<float>(size);
        const auto getSlope = [size, shortSize](size_t index, bool isWide)
        {
            constexpr float HALF_PI = std::numbers::pi_v<float> / 2;
            const size_t slope = isWide ? size : std::min(size, shortSize);
            const size_t flat = (size - slope) / 2;
            if(index < flat || index >= flat + slope)
            {
                return index < flat ? 0.0F : 1.0F;
            }
            const float rise = std::sin((static_cast<float>(index - flat) + 0.5F) / static_cast<float>(slope) * HALF_PI);
            return std::sin(HALF_PI * rise * rise);
        };
        std::vector<float> block(sound.size());
        for(size_t index = 0; index < size; index++)
        {
            block[index] = sound[index] * getSlope(index, isLastLong) * scale;
            block[size + index] = sound[size + index] * getSlope(size - 1 - index, isNextLong) * scale;
        }
        std::vector<float> spectrum(size);
        transform.Split(block, spectrum);
        return spectrum;
    }

    const NVorbisPacker* packer;
    quint64 firstFrame;
    size_t frameCount;
    std::vector<std::vector<float>> channels; // in the order of the file
};

NVorbisPacker::NScale::NScale(const NVorbisBooks::NSize& size, quint32 rate, double tone)
    : size(&size)
    , limit(std::min(size.blockSize / 2, static_cast<size_t>(tone * static_cast<double>(size.blockSize) / rate) + 1))
    , hearing(rate, size.blockSize / 2, 0.5F, GetEdges(size.lines))
{
    const std::vector<size_t> sorted = GetSorted(size.lines);
    for(const size_t place : size.lines.GetPlaces())
    {
        this->bands.push_back(static_cast<size_t>(std::ranges::lower_bound(sorted, place) - sorted.begin()));
    }
}

NVorbisPacker::NVorbisPacker(quint32 rate, std::vector<size_t> order, quint32 bitrate)
    : order(std::move(order))
    , books(rate, static_cast<unsigned>(this->order.size()))
    , frameBits(bitrate * 1000.0 * static_cast<double>(GetFrameSize()) / rate)
{
    constexpr double GAIN = 1.25; // This codec needs fewer bits than MP3.
    const double tone = NHearing::GetHighestTone(bitrate * GAIN / static_cast<double>(this->order.size()));
    for(const bool isLong : { false, true })
    {
        const NVorbisBooks::NSize& size = this->books.GetSize(isLong);
        this->scales.emplace_back(size, rate, tone);
        this->transforms.push_back(std::make_shared<const NCosineTransform>(size.blockSize / 2));
    }
}

size_t NVorbisPacker::GetFrameSize() const
{
    return this->books.GetSize(true).blockSize / 2;
}

size_t NVorbisPacker::GetBefore() const
{
    return 2 * GetFrameSize();
}

const NVorbisBooks& NVorbisPacker::GetBooks() const
{
    return this->books;
}

size_t NVorbisPacker::GetBlockSize(std::span<const quint8> packet) const
{
    constexpr quint8 LONG = 2;
    return this->books.GetSize((packet.front() & LONG) != 0).blockSize;
}

std::vector<std::vector<quint8>> NVorbisPacker::Pack(std::span<const float> samples, quint64 firstFrame, size_t frameCount) const
{
    std::vector<std::vector<quint8>> packets = NRun(*this, samples, firstFrame, frameCount).Pack();
    return packets;
}

}
