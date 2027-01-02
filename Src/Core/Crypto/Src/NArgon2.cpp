#include "NArgon2.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NArchiveError.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr size_t BLOCK_WORDS = 128; // 1 KB
constexpr size_t ROW_WORDS = 16;
constexpr quint32 SLICES = 4; // All lanes wait for each other after each one.
constexpr quint32 VERSION = 0x13;

using NBlock = std::array<quint64, BLOCK_WORDS>;

QByteArray ToBytes(quint32 number)
{
    QByteArray bytes(sizeof(number), '\0');
    qToLittleEndian(number, bytes.data());
    return bytes;
}

QByteArray MakeHash(const QByteArray& data, qsizetype size)
{
    const NHash::Algorithm algorithm = size == 32 ? NHash::Blake2b_256 : (size == 48 ? NHash::Blake2b_384 : NHash::Blake2b_512);
    const QByteArray hash = NHash::hash(ToBytes(static_cast<quint32>(size)) + data, algorithm);
    return hash;
}

// A chain of hashes, of which half of each is used
NBlock MakeBlock(const QByteArray& data)
{
    constexpr qsizetype SIZE = BLOCK_WORDS * sizeof(quint64);
    constexpr qsizetype HALF = 32;
    QByteArray last = NHash::hash(ToBytes(static_cast<quint32>(SIZE)) + data, NHash::Blake2b_512);
    QByteArray all = last.first(HALF);
    while(all.size() < SIZE)
    {
        last = NHash::hash(last, NHash::Blake2b_512);
        all += all.size() + last.size() < SIZE ? last.first(HALF) : last; // The last one counts as a whole.
    }
    NBlock block;
    qFromLittleEndian<quint64>(all.constData(), BLOCK_WORDS, block.data());
    return block;
}

inline void MixQuarter(quint64& a, quint64& b, quint64& c, quint64& d)
{
    const auto add = [](quint64 x, quint64 y)
    {
        return x + y + 2 * (x & 0xFFFFFFFF) * (y & 0xFFFFFFFF);
    };
    a = add(a, b);
    d = std::rotr(d ^ a, 32);
    c = add(c, d);
    b = std::rotr(b ^ c, 24);
    a = add(a, b);
    d = std::rotr(d ^ a, 16);
    c = add(c, d);
    b = std::rotr(b ^ c, 63);
}

// step: from one pair of words to the next
inline void MixWords(quint64* words, size_t step)
{
    const auto at = [words, step](size_t index) -> quint64&
    {
        return words[index / 2 * step + index % 2];
    };
    MixQuarter(at(0), at(4), at(8), at(12));
    MixQuarter(at(1), at(5), at(9), at(13));
    MixQuarter(at(2), at(6), at(10), at(14));
    MixQuarter(at(3), at(7), at(11), at(15));
    MixQuarter(at(0), at(5), at(10), at(15));
    MixQuarter(at(1), at(6), at(11), at(12));
    MixQuarter(at(2), at(7), at(8), at(13));
    MixQuarter(at(3), at(4), at(9), at(14));
}

// out gets the mix of both blocks. isAdded: on top of what is there
void Mix(const NBlock& first, const NBlock& second, NBlock& out, bool isAdded)
{
    NBlock both;
    for(size_t index = 0; index < BLOCK_WORDS; index++)
    {
        both[index] = first[index] ^ second[index];
    }
    NBlock mixed = both;
    for(size_t row = 0; row < BLOCK_WORDS; row += ROW_WORDS)
    {
        MixWords(mixed.data() + row, 2);
    }
    for(size_t column = 0; column < ROW_WORDS; column += 2)
    {
        MixWords(mixed.data() + column, ROW_WORDS);
    }
    for(size_t index = 0; index < BLOCK_WORDS; index++)
    {
        out[index] = mixed[index] ^ both[index] ^ (isAdded ? out[index] : 0);
    }
}

class NFiller final
{
public:
    NFiller(const NArgon2::NSettings& settings, const QByteArray& start)
        : settings(settings)
        , sliceSize(settings.memory / (SLICES * settings.lanes))
        , laneSize(sliceSize * SLICES)
        , blocks(size_t{ laneSize } * settings.lanes)
    {
        for(quint32 lane = 0; lane < settings.lanes; lane++)
        {
            for(quint32 column = 0; column < 2; column++)
            {
                At(lane, column) = MakeBlock(start + ToBytes(column) + ToBytes(lane));
            }
        }
    }

    void Run()
    {
        for(quint32 pass = 0; pass < this->settings.passes; pass++)
        {
            for(quint32 slice = 0; slice < SLICES; slice++)
            {
                std::vector<std::jthread> threads;
                for(quint32 lane = 1; lane < this->settings.lanes; lane++)
                {
                    threads.emplace_back([this, pass, slice, lane]
                                         {
                                             Fill(pass, slice, lane);
                                         });
                }
                Fill(pass, slice, 0);
            }
        }
    }

    [[nodiscard]] QByteArray GetResult() const
    {
        NBlock sum{};
        for(quint32 lane = 0; lane < this->settings.lanes; lane++)
        {
            const NBlock& last = this->blocks[size_t{ lane } * this->laneSize + this->laneSize - 1];
            for(size_t index = 0; index < BLOCK_WORDS; index++)
            {
                sum[index] ^= last[index];
            }
        }
        QByteArray bytes(sizeof(NBlock), '\0');
        qToLittleEndian<quint64>(sum.data(), BLOCK_WORDS, bytes.data());
        return bytes;
    }

private:
    [[nodiscard]] NBlock& At(quint32 lane, quint32 column)
    {
        return this->blocks[size_t{ lane } * this->laneSize + column];
    }

    void Fill(quint32 pass, quint32 slice, quint32 lane)
    {
        const bool isIndependent = this->settings.kind == NArgon2::NKind::INDEPENDENT || (this->settings.kind == NArgon2::NKind::MIXED && pass == 0 && slice < SLICES / 2);
        NBlock numbers{};
        NBlock counter{ pass, lane, slice, this->blocks.size(), this->settings.passes, static_cast<quint64>(this->settings.kind) };
        const quint32 first = pass == 0 && slice == 0 ? 2 : 0; // Two blocks are there already.
        for(quint32 index = first; index < this->sliceSize; index++)
        {
            if(isIndependent && (index == first || index % BLOCK_WORDS == 0))
            {
                constexpr size_t COUNTER_PLACE = 6;
                const NBlock zeros{};
                counter[COUNTER_PLACE]++;
                Mix(zeros, counter, numbers, false);
                Mix(zeros, NBlock(numbers), numbers, false);
            }
            const quint32 column = slice * this->sliceSize + index;
            const NBlock& previous = At(lane, (column == 0 ? this->laneSize : column) - 1);
            const quint64 number = isIndependent ? numbers[index % BLOCK_WORDS] : previous[0];
            const quint32 otherLane = pass == 0 && slice == 0 ? lane : static_cast<quint32>((number >> 32) % this->settings.lanes);
            const NBlock& other = At(otherLane, FindColumn(pass, slice, index, static_cast<quint32>(number), otherLane == lane));
            Mix(previous, other, At(lane, column), pass > 0);
        }
    }

    // Takes one of the blocks that are finished, with more weight on the last ones.
    [[nodiscard]] quint32 FindColumn(quint32 pass, quint32 slice, quint32 index, quint32 number, bool isSameLane) const
    {
        const quint32 done = pass == 0 ? slice * this->sliceSize : this->laneSize - this->sliceSize;
        const quint32 count = isSameLane ? done + index - 1 : done - (index == 0 ? 1 : 0);
        const quint64 square = quint64{ number } * number >> 32;
        const quint32 distance = static_cast<quint32>(count * square >> 32);
        const quint32 start = pass == 0 ? 0 : (slice + 1) * this->sliceSize;
        return static_cast<quint32>((quint64{ start } + count - 1 - distance) % this->laneSize);
    }

    NArgon2::NSettings settings;
    quint32 sliceSize;
    quint32 laneSize;
    std::vector<NBlock> blocks;
};

}

QByteArray NArgon2::MakeKey(const QByteArray& password, const QByteArray& salt, const NSettings& settings, const qsizetype size)
{
    constexpr quint32 MAX_MEMORY = 4 * 1024 * 1024;
    constexpr quint32 MAX_PASSES = 1000;
    constexpr quint32 MAX_LANES = 64;
    constexpr quint32 MIN_PER_LANE = 8;
    constexpr quint32 FUZZING_MEMORY = 1024;
    NSettings used = settings;
    if(IS_FUZZING)
    {
        used = { settings.kind, 1, FUZZING_MEMORY, std::clamp(settings.lanes, 1U, 2U) };
    }
    if(used.memory > MAX_MEMORY || used.passes > MAX_PASSES || used.lanes > MAX_LANES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(used.lanes == 0 || used.passes == 0 || used.memory < MIN_PER_LANE * used.lanes || (size != 32 && size != 48 && size != 64))
    {
        ThrowDamaged();
    }
    QByteArray start;
    for(const quint32 number : { used.lanes, static_cast<quint32>(size), used.memory, used.passes, VERSION, static_cast<quint32>(used.kind) })
    {
        start += ToBytes(number);
    }
    for(const QByteArray& text : { password, salt, QByteArray(), QByteArray() })
    {
        start += ToBytes(static_cast<quint32>(text.size())) + text;
    }
    NFiller filler(used, NHash::hash(start, NHash::Blake2b_512));
    filler.Run();
    const QByteArray key = MakeHash(filler.GetResult(), size);
    return key;
}

}
