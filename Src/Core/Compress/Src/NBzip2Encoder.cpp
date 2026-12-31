#include "NBzip2Encoder.h"

#include "NBzip2Block.h"
#include "NHuffmanLengths.h"
#include "NRotationSorter.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SIZE_UNIT = 100000;
constexpr size_t RESERVED_SIZE = 19; // blocks stay a little smaller, as decoders expect
constexpr quint32 BLOCK_MAGIC_HIGH = 0x314159;
constexpr quint32 BLOCK_MAGIC_LOW = 0x265359;
constexpr quint32 END_MAGIC_HIGH = 0x177245;
constexpr quint32 END_MAGIC_LOW = 0x385090;
constexpr size_t RUN_LENGTH = 4;
constexpr size_t MAX_RUN = 255 + RUN_LENGTH;
constexpr size_t GROUP_SIZE = 50;
constexpr size_t MAX_TABLES = 6;
constexpr size_t MAX_SYMBOLS = 258;
constexpr unsigned MAX_CODE_BITS = 17;
constexpr int TABLE_ROUNDS = 4;
constexpr quint16 RUN_A = 0;
constexpr quint16 RUN_B = 1;

// One packed block, and the checksum of its original data
struct NPackedBlock
{
    NMsbBitWriter bits;
    quint32 crc = 0;
};

class NBzip2Packer final
{
public:
    explicit NBzip2Packer(size_t maxSize)
        : maxSize(maxSize)
    {
    }

    // Packs the start of the data as one block, and removes it from the data.
    [[nodiscard]] NPackedBlock PackNext(std::span<const quint8>& data)
    {
        const size_t count = PackRuns(data);
        NPackedBlock block;
        block.crc = NBzip2Block::GetCrc(data.data(), count);
        data = data.subspan(count);

        const std::vector<qint32>& starts = this->sorter.Sort(this->runs);
        const auto origin = std::find(starts.begin(), starts.end(), 0);
        MakeSymbols(starts);
        ChooseTables();
        Write(block, static_cast<quint32>(origin - starts.begin()));
        return block;
    }

private:
    using NLengths = std::array<quint8, MAX_SYMBOLS>;

    // Replaces 4 to 259 equal bytes with 4 bytes and a count, until the block is full. Returns how much data was used.
    size_t PackRuns(std::span<const quint8> data)
    {
        this->runs.clear();
        this->runs.reserve(this->maxSize);
        size_t pos = 0;
        while(pos < data.size() && this->runs.size() + RUN_LENGTH + 1 <= this->maxSize)
        {
            const quint8 value = data[pos];
            size_t run = 1;
            const size_t limit = std::min(data.size() - pos, MAX_RUN);
            while(run < limit && data[pos + run] == value)
            {
                run++;
            }
            this->runs.insert(this->runs.end(), std::min(run, RUN_LENGTH), value);
            if(run >= RUN_LENGTH)
            {
                this->runs.push_back(static_cast<quint8>(run - RUN_LENGTH));
            }
            pos += run;
        }
        return pos;
    }

    // The last bytes of the sorted rotations, coded by how recently they appeared
    void MakeSymbols(const std::vector<qint32>& starts)
    {
        this->isUsed.fill(false);
        for(const quint8 byte : this->runs)
        {
            this->isUsed[byte] = true;
        }
        std::array<quint8, 256> order;
        size_t usedCount = 0;
        for(size_t byte = 0; byte < 256; byte++)
        {
            if(this->isUsed[byte])
            {
                order[usedCount++] = static_cast<quint8>(byte);
            }
        }
        this->symbolCount = usedCount + 2;

        this->symbols.clear();
        this->symbols.reserve(this->runs.size() + 1);
        size_t zeroCount = 0;
        const auto addZeros = [&]
        {
            // The count in a number system with the digits 1 and 2
            for(; zeroCount > 0; zeroCount = (zeroCount - 1) / 2)
            {
                this->symbols.push_back(zeroCount % 2 == 1 ? RUN_A : RUN_B);
            }
        };
        for(const qint32 start : starts)
        {
            const quint8 byte = this->runs[start > 0 ? static_cast<size_t>(start) - 1 : this->runs.size() - 1];
            if(byte == order[0])
            {
                zeroCount++;
                continue;
            }
            addZeros();
            quint8 previous = order[0];
            size_t index = 0;
            while(previous != byte && index + 1 < order.size())
            {
                index++;
                std::swap(previous, order[index]);
            }
            order[0] = byte;
            this->symbols.push_back(static_cast<quint16>(index + 1));
        }
        addZeros();
        this->symbols.push_back(static_cast<quint16>(this->symbolCount - 1)); // end of block
    }

    // Groups of 50 symbols choose the table that fits best. Then each table is made again for its groups.
    void ChooseTables()
    {
        const size_t count = this->symbols.size();
        this->tableCount = count < 200 ? 2 : count < 600 ? 3
                                         : count < 1200  ? 4
                                         : count < 2400  ? 5
                                                         : MAX_TABLES;
        const size_t groupCount = (count + GROUP_SIZE - 1) / GROUP_SIZE;
        this->selectors.assign(groupCount, 0);

        // At the start, each table is for a range of symbols, with about the same number of uses.
        std::array<quint32, MAX_SYMBOLS> counts{};
        for(const quint16 symbol : this->symbols)
        {
            counts[symbol]++;
        }
        size_t symbol = 0;
        size_t leftCount = count;
        for(size_t table = 0; table < this->tableCount; table++)
        {
            const size_t target = leftCount / (this->tableCount - table);
            size_t sum = 0;
            constexpr quint8 UNLIKELY_LENGTH = 15;
            this->lengths[table].fill(UNLIKELY_LENGTH);
            while(symbol < this->symbolCount && (sum < target || table + 1 == this->tableCount))
            {
                this->lengths[table][symbol] = 0;
                sum += counts[symbol];
                symbol++;
            }
            leftCount -= sum;
        }

        for(int round = 0; round < TABLE_ROUNDS; round++)
        {
            std::array<std::array<quint32, MAX_SYMBOLS>, MAX_TABLES> tableCounts{};
            // The lengths of one symbol in all tables in one number, to add them at once
            std::array<std::array<quint16, 8>, MAX_SYMBOLS> costs{};
            for(size_t table = 0; table < this->tableCount; table++)
            {
                for(size_t index = 0; index < this->symbolCount; index++)
                {
                    costs[index][table] = this->lengths[table][index];
                }
            }
            for(size_t group = 0; group < groupCount; group++)
            {
                const std::span<const quint16> part = GetGroup(group);
                std::array<quint16, 8> sums{};
                for(const quint16 item : part)
                {
                    for(size_t table = 0; table < sums.size(); table++)
                    {
                        sums[table] = static_cast<quint16>(sums[table] + costs[item][table]);
                    }
                }
                const auto best = std::min_element(sums.begin(), sums.begin() + static_cast<ptrdiff_t>(this->tableCount));
                const size_t table = static_cast<size_t>(best - sums.begin());
                this->selectors[group] = static_cast<quint8>(table);
                for(const quint16 item : part)
                {
                    tableCounts[table][item]++;
                }
            }
            for(size_t table = 0; table < this->tableCount; table++)
            {
                // Every symbol needs a code, even in tables that do not use it.
                for(quint32& item : std::span(tableCounts[table]).first(this->symbolCount))
                {
                    item = std::max(item, 1U);
                }
                NHuffmanLengths::Make(std::span(tableCounts[table]).first(this->symbolCount), MAX_CODE_BITS, this->lengths[table]);
            }
        }
    }

    [[nodiscard]] std::span<const quint16> GetGroup(size_t group) const
    {
        const size_t start = group * GROUP_SIZE;
        const std::span<const quint16> part = std::span(this->symbols).subspan(start, std::min(GROUP_SIZE, this->symbols.size() - start));
        return part;
    }

    void Write(NPackedBlock& block, quint32 origin)
    {
        NMsbBitWriter& writer = block.bits;
        writer.Write(BLOCK_MAGIC_HIGH, 24);
        writer.Write(BLOCK_MAGIC_LOW, 24);
        writer.Write(block.crc, 32);
        writer.Write(0, 1); // not randomized
        writer.Write(origin, 24);
        WriteUsedBytes(writer);
        writer.Write(static_cast<quint32>(this->tableCount), 3);
        writer.Write(static_cast<quint32>(this->selectors.size()), 15);
        WriteSelectors(writer);

        std::array<std::array<quint32, MAX_SYMBOLS>, MAX_TABLES> codes{};
        for(size_t table = 0; table < this->tableCount; table++)
        {
            const std::span<const quint8> tableLengths = std::span(this->lengths[table]).first(this->symbolCount);
            NHuffmanLengths::MakeCodes(tableLengths, codes[table]);
            quint8 current = tableLengths[0];
            writer.Write(current, 5);
            for(const quint8 length : tableLengths)
            {
                for(; current < length; current++)
                {
                    writer.Write(0b10, 2);
                }
                for(; current > length; current--)
                {
                    writer.Write(0b11, 2);
                }
                writer.Write(0, 1);
            }
        }
        for(size_t group = 0; group < this->selectors.size(); group++)
        {
            const NLengths& groupLengths = this->lengths[this->selectors[group]];
            const std::array<quint32, MAX_SYMBOLS>& groupCodes = codes[this->selectors[group]];
            for(const quint16 symbol : GetGroup(group))
            {
                writer.Write(groupCodes[symbol], groupLengths[symbol]);
            }
        }
    }

    void WriteUsedBytes(NMsbBitWriter& writer) const
    {
        std::array<quint32, 16> rows{};
        quint32 usedRows = 0;
        for(size_t byte = 0; byte < 256; byte++)
        {
            if(this->isUsed[byte])
            {
                rows[byte / 16] |= 0x8000U >> (byte % 16);
                usedRows |= 0x8000U >> (byte / 16);
            }
        }
        writer.Write(usedRows, 16);
        for(const quint32 row : rows)
        {
            if(row != 0)
            {
                writer.Write(row, 16);
            }
        }
    }

    void WriteSelectors(NMsbBitWriter& writer) const
    {
        std::array<quint8, MAX_TABLES> order{ 0, 1, 2, 3, 4, 5 };
        for(const quint8 selector : this->selectors)
        {
            unsigned index = 0;
            while(order[index] != selector)
            {
                index++;
            }
            for(unsigned slot = index; slot > 0; slot--)
            {
                order[slot] = order[slot - 1];
            }
            order[0] = selector;
            writer.Write((1U << (index + 1)) - 2, index + 1); // index times 1, then 0
        }
    }

    size_t maxSize;
    std::vector<quint8> runs;
    NRotationSorter sorter;
    std::array<bool, 256> isUsed{};
    std::vector<quint16> symbols;
    size_t symbolCount = 0; // different symbols
    size_t tableCount = 0;
    std::vector<quint8> selectors;
    std::array<NLengths, MAX_TABLES> lengths{};
};

}

NBzip2Encoder::NBzip2Encoder(NPackLevel level)
    : sizeDigit(level == NPackLevel::FAST ? 3 : 9)
{
}

size_t NBzip2Encoder::GetBlockSize() const
{
    return this->sizeDigit * SIZE_UNIT - RESERVED_SIZE;
}

void NBzip2Encoder::Begin(NByteSink& sink)
{
    const std::array<quint8, 4> header{ 'B', 'Z', 'h', static_cast<quint8>('0' + this->sizeDigit) };
    sink.Write(header);
}

void NBzip2Encoder::Finish(NByteSink& sink)
{
    this->writer.Write(END_MAGIC_HIGH, 24);
    this->writer.Write(END_MAGIC_LOW, 24);
    this->writer.Write(this->streamCrc, 32);
    this->writer.Align();
    sink.Write(this->writer.TakeBytes());
}

NOrderedPool::NStep NBzip2Encoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    const size_t size = data.size();
    std::vector<NPackedBlock> blocks;
    NBzip2Packer packer(GetBlockSize());
    while(!data.empty())
    {
        // Usually one block, but short runs make the data longer.
        blocks.push_back(packer.PackNext(data));
    }
    Advance(size);
    return [this, blocks = std::move(blocks), &sink]
    {
        for(const NPackedBlock& block : blocks)
        {
            this->writer.Append(block.bits);
            this->streamCrc = std::rotl(this->streamCrc, 1) ^ block.crc;
        }
        sink.Write(this->writer.TakeBytes());
    };
}

}
