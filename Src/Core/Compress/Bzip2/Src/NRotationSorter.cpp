#include "NRotationSorter.h"

namespace NoAdZip
{

namespace
{

constexpr qint32 BYTE_COUNT = 256;

// Sorts the suffixes of a text by induced sorting (SA-IS by Nong, Zhang and Chan).
// A suffix is "falling" if it is larger than the next one, or else "rising".
// A "valley" is a rising suffix after a falling one. The order of the valleys gives the order of all others.
template <typename NLetter>
class NSuffixSorter final
{
public:
    NSuffixSorter(const NLetter* text, qint32* order, qint32 size, qint32 letterCount)
        : text(text)
        , order(order)
        , size(size)
        , counts(static_cast<size_t>(letterCount))
        , places(static_cast<size_t>(letterCount))
    {
    }

    void Run()
    {
        for(qint32 pos = 0; pos < this->size; pos++)
        {
            this->counts[this->text[pos]]++;
        }
        std::fill_n(this->order, this->size, 0);
        qint32 valleyCount = 0;
        SetToEnds();
        ForEachValley([&](qint32 pos, qint32)
                      {
                          this->order[--this->places[this->text[pos]]] = pos;
                          valleyCount++;
                      });
        if(valleyCount > 1)
        {
            Induce<true>();
            SortValleys(valleyCount);
        }
        Induce<false>();
    }

private:
    // From the last to the first, with the position of the next one, or 0 after the last one.
    template <typename NVisit>
    void ForEachValley(const NVisit& visit) const
    {
        qint32 next = 0;
        bool isRising = false;
        for(qint32 pos = this->size - 2; pos >= 0; pos--)
        {
            const NLetter letter = this->text[pos];
            const NLetter after = this->text[pos + 1];
            const bool isNowRising = letter < after || (letter == after && isRising);
            if(isRising && !isNowRising)
            {
                visit(pos + 1, next);
                next = pos + 1;
            }
            isRising = isNowRising;
        }
    }

    void SetToStarts()
    {
        std::exclusive_scan(this->counts.begin(), this->counts.end(), this->places.begin(), 0);
    }

    void SetToEnds()
    {
        std::inclusive_scan(this->counts.begin(), this->counts.end(), this->places.begin());
    }

    // Puts all suffixes in order, from the valleys that are already at the ends of their buckets.
    // To find valleys, only the valleys are kept, and they are marked with ~.
    template <bool isForValleys>
    void Induce()
    {
        // Falling suffixes from the left. A suffix marked with ~ has a rising one before it, which waits for the second pass.
        SetToStarts();
        const auto addFalling = [this](qint32 pos)
        {
            const NLetter letter = this->text[pos];
            const bool isBeforeRising = pos > 0 && this->text[pos - 1] < letter;
            this->order[this->places[letter]++] = isBeforeRising ? ~pos : pos;
        };
        addFalling(this->size - 1);
        for(qint32 index = 0; index < this->size; index++)
        {
            const qint32 pos = this->order[index];
            this->order[index] = isForValleys && pos > 0 ? 0 : ~pos;
            if(pos > 0)
            {
                addFalling(pos - 1);
            }
        }

        // Rising suffixes from the right
        SetToEnds();
        for(qint32 index = this->size - 1; index >= 0; index--)
        {
            const qint32 pos = this->order[index];
            if(pos > 0)
            {
                const qint32 before = pos - 1;
                const NLetter letter = this->text[before];
                const bool isValley = before > 0 && this->text[before - 1] > letter;
                this->order[--this->places[letter]] = isValley || (!isForValleys && before == 0) ? ~before : before;
                if(isForValleys)
                {
                    this->order[index] = 0;
                }
            }
            else if(!isForValleys)
            {
                this->order[index] = ~pos;
            }
        }
    }

    // The valleys are sorted up to the next valley. Sorts them completely, and puts them at the ends of their buckets.
    void SortValleys(qint32 valleyCount)
    {
        qint32 found = 0;
        for(qint32 index = 0; index < this->size; index++)
        {
            const qint32 pos = this->order[index];
            // ~0 is an empty place too: a valley is never at the start.
            if(pos < -1)
            {
                this->order[found++] = ~pos;
            }
        }

        // Give equal parts the same name. Valleys are at least two apart, so half of the position is a free place for each.
        qint32* const names = this->order + valleyCount;
        std::fill(names, this->order + this->size, 0);
        ForEachValley([&](qint32 pos, qint32 next)
                      {
                          names[pos / 2] = next > 0 ? next - pos + 1 : 0;
                      });
        qint32 name = 0;
        qint32 previous = 0;
        qint32 previousLength = 0;
        for(qint32 index = 0; index < valleyCount; index++)
        {
            const qint32 pos = this->order[index];
            const qint32 length = names[pos / 2];
            // The last part (length 0) ends with the text, so no other is equal.
            const bool isEqual = length > 0 && length == previousLength && std::equal(this->text + pos, this->text + pos + length, this->text + previous);
            name += isEqual ? 0 : 1;
            names[pos / 2] = name;
            previous = pos;
            previousLength = length;
        }

        if(name < valleyCount)
        {
            // Sort the text of the names. It is at most half as long.
            qint32* const nameText = this->order + this->size - valleyCount;
            qint32 target = this->size;
            for(qint32 index = this->size - 1; index >= valleyCount; index--)
            {
                if(this->order[index] > 0)
                {
                    this->order[--target] = this->order[index] - 1;
                }
            }
            NSuffixSorter<qint32>(nameText, this->order, valleyCount, name).Run();
            target = this->size;
            ForEachValley([&](qint32 pos, qint32)
                          {
                              this->order[--target] = pos;
                          });
            for(qint32 index = 0; index < valleyCount; index++)
            {
                this->order[index] = nameText[this->order[index]];
            }
        }

        std::fill(this->order + valleyCount, this->order + this->size, 0);
        SetToEnds();
        for(qint32 index = valleyCount - 1; index >= 0; index--)
        {
            const qint32 pos = std::exchange(this->order[index], 0);
            this->order[--this->places[this->text[pos]]] = pos;
        }
    }

    const NLetter* const text;
    qint32* const order;
    const qint32 size;
    std::vector<qint32> counts;
    std::vector<qint32> places; // the next free place of each letter
};

struct NSmallest
{
    size_t start = 0;  // of the smallest rotation
    size_t period = 0; // the data repeats after this many bytes
};

[[nodiscard]] NSmallest FindSmallest(std::span<const quint8> data)
{
    const size_t size = data.size();
    const auto wrap = [size](size_t pos)
    {
        return pos < size ? pos : pos - size;
    };
    size_t first = 0;
    size_t second = 1;
    size_t length = 0;
    while(first < size && second < size && length < size)
    {
        const quint8 firstByte = data[wrap(first + length)];
        const quint8 secondByte = data[wrap(second + length)];
        if(firstByte == secondByte)
        {
            length++;
            continue;
        }
        // No start inside the equal part can be the smallest one.
        (firstByte > secondByte ? first : second) += length + 1;
        second += first == second ? 1 : 0;
        length = 0;
    }
    NSmallest smallest{ std::min(first, second), size };
    if(length == size)
    {
        smallest.period = std::max(first, second) - smallest.start;
    }
    return smallest;
}

}

const std::vector<qint32>& NRotationSorter::Sort(std::span<const quint8> data)
{
    // The suffixes of the smallest rotation have the same order as the rotations, if nothing repeats.
    const NSmallest smallest = FindSmallest(data);
    this->bytes.assign(data.begin(), data.end());
    std::rotate(this->bytes.begin(), this->bytes.begin() + static_cast<ptrdiff_t>(smallest.start), this->bytes.end());
    this->starts.resize(data.size());
    const qint32 period = static_cast<qint32>(smallest.period);
    NSuffixSorter<quint8>(this->bytes.data(), this->starts.data(), period, BYTE_COUNT).Run();

    const qint32 size = static_cast<qint32>(data.size());
    const qint32 repeats = size / period;
    // From the end, because repeated data needs more places than there are now.
    for(qint32 index = period - 1; index >= 0; index--)
    {
        qint32 start = this->starts[static_cast<size_t>(index)] + static_cast<qint32>(smallest.start);
        for(qint32 repeat = 0; repeat < repeats; repeat++)
        {
            start -= start >= size ? size : 0;
            this->starts[static_cast<size_t>(index * repeats + repeat)] = start;
            start += period;
        }
    }
    return this->starts;
}

}
