#include "NBzip2Block.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 CRC_POLYNOMIAL = 0x04C11DB7;
constexpr size_t CRC_SLICES = 8;
constexpr size_t GROUP_SIZE = 50; // symbols coded with the same table
constexpr quint32 MAX_CODE_LENGTH = 20;
constexpr size_t RUN_LENGTH = 4; // this many equal bytes are followed by a repeat count
constexpr size_t MAX_REPEAT = 255;

using NCrcTables = std::array<std::array<quint32, 256>, CRC_SLICES>;

// BZip2 uses the CRC-32 polynomial from the highest bit, unlike zip.
constexpr NCrcTables MakeCrcTables()
{
    NCrcTables tables{};
    for(quint32 value = 0; value < 256; value++)
    {
        quint32 crc = value << 24;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = (crc << 1) ^ ((crc >> 31) ? CRC_POLYNOMIAL : 0);
        }
        tables[0][value] = crc;
    }
    for(size_t slice = 1; slice < CRC_SLICES; slice++)
    {
        for(size_t value = 0; value < 256; value++)
        {
            const quint32 previous = tables[slice - 1][value];
            tables[slice][value] = (previous << 8) ^ tables[0][previous >> 24];
        }
    }
    return tables;
}

constexpr NCrcTables CRC_TABLES = MakeCrcTables();

// Moves the byte at rank to the front and returns it.
[[gnu::always_inline]] inline quint8 MoveToFront(std::array<quint8, 256>& order, size_t rank)
{
    const quint8 value = order[rank];
    if(rank < sizeof(quint64)) [[likely]]
    {
        // Most ranks are small, and calling memmove takes longer than this.
        const quint64 old = qFromLittleEndian<quint64>(order.data());
        const quint64 changed = ~quint64{ 0 } >> (8 * (sizeof(quint64) - 1 - rank));
        qToLittleEndian((old & ~changed) | (((old << 8) | value) & changed), order.data());
    }
    else
    {
        std::memmove(order.data() + 1, order.data(), rank);
        order[0] = value;
    }
    return value;
}

}

quint32 NBzip2Block::GetCrc(const quint8* data, size_t size)
{
    quint32 crc = 0xFFFFFFFF;
    while(size >= CRC_SLICES)
    {
        const quint32 high = crc ^ qFromBigEndian<quint32>(data);
        const quint32 low = qFromBigEndian<quint32>(data + 4);
        crc = CRC_TABLES[7][high >> 24] ^ CRC_TABLES[6][(high >> 16) & 0xFF] ^ CRC_TABLES[5][(high >> 8) & 0xFF] ^ CRC_TABLES[4][high & 0xFF] ^ CRC_TABLES[3][low >> 24] ^ CRC_TABLES[2][(low >> 16) & 0xFF] ^ CRC_TABLES[1][(low >> 8) & 0xFF] ^ CRC_TABLES[0][low & 0xFF];
        data += CRC_SLICES;
        size -= CRC_SLICES;
    }
    for(size_t index = 0; index < size; index++)
    {
        crc = (crc << 8) ^ CRC_TABLES[0][(crc >> 24) ^ data[index]];
    }
    return ~crc;
}

void NBzip2Block::Decode(NMsbBitReader& reader, quint32 level, bool hasHeader, std::vector<quint8>& out)
{
    quint32 expectedCrc = 0;
    if(hasHeader)
    {
        expectedCrc = reader.Read(32);
        const bool isRandomized = reader.Read(1) != 0;
        if(isRandomized)
        {
            ThrowUnsupported(QStringLiteral("BZip2 0.9.0"));
        }
    }
    const quint32 origin = reader.Read(24);
    ReadTables(reader);
    ReadSymbols(reader, level * SIZE_PER_LEVEL);
    if(origin >= this->blockSize)
    {
        ThrowDamaged();
    }
    const size_t start = out.size();
    Restore(origin, out);
    if(hasHeader && GetCrc(out.data() + start, out.size() - start) != expectedCrc)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
}

void NBzip2Block::ReadTables(NMsbBitReader& reader)
{
    const quint32 usedGroups = reader.Read(16);
    this->usedCount = 0;
    for(quint32 group = 0; group < 16; group++)
    {
        if(usedGroups & (0x8000U >> group))
        {
            const quint32 used = reader.Read(16);
            for(quint32 index = 0; index < 16; index++)
            {
                if(used & (0x8000U >> index))
                {
                    this->usedBytes[this->usedCount++] = static_cast<quint8>(group * 16 + index);
                }
            }
        }
    }

    const quint32 tableCount = reader.Read(3);
    const quint32 storedSelectors = reader.Read(15);
    if(this->usedCount == 0 || tableCount < 2 || tableCount > MAX_TABLES || storedSelectors == 0)
    {
        ThrowDamaged();
    }
    std::array<quint8, MAX_TABLES> order{ 0, 1, 2, 3, 4, 5 };
    for(quint32 index = 0; index < storedSelectors; index++)
    {
        reader.Fill();
        quint32 rank = 0;
        while(reader.Take(1) != 0)
        {
            rank++;
            if(rank >= tableCount)
            {
                ThrowDamaged();
            }
        }
        std::rotate(order.begin(), order.begin() + rank, order.begin() + rank + 1);
        if(index < MAX_SELECTORS)
        {
            this->selectors[index] = order[0];
        }
    }
    this->selectorCount = std::min<size_t>(storedSelectors, MAX_SELECTORS);

    const quint32 symbolCount = this->usedCount + 2;
    for(quint32 table = 0; table < tableCount; table++)
    {
        std::array<quint8, MAX_SYMBOLS> lengths{};
        quint32 length = reader.Read(5);
        for(quint32 symbol = 0; symbol < symbolCount; symbol++)
        {
            while(true)
            {
                if(length < 1 || length > MAX_CODE_LENGTH)
                {
                    ThrowDamaged();
                }
                reader.Fill();
                if(reader.Take(1) == 0)
                {
                    break;
                }
                length += reader.Take(1) == 0 ? 1 : -1;
            }
            lengths[symbol] = static_cast<quint8>(length);
        }
        this->tables[table].Build(lengths.data(), symbolCount);
    }
}

void NBzip2Block::ReadSymbols(NMsbBitReader& reader, size_t maxSize)
{
    this->links.resize(std::max(this->links.size(), maxSize + 1));
    this->byteCounts.fill(0);

    std::array<quint8, 256> order = this->usedBytes;
    const quint32 endSymbol = this->usedCount + 1;
    quint32* links = this->links.data();
    NMsbBitReader bits = reader;
    size_t size = 0;
    size_t runSize = 0;
    size_t runUnit = 1;
    bool isEnd = false;
    for(size_t group = 0; group < this->selectorCount && !isEnd; group++)
    {
        const NHuffmanTable<MAX_SYMBOLS>& table = this->tables[this->selectors[group]];
        for(size_t index = 0; index < GROUP_SIZE; index++)
        {
            if(index % 2 == 0)
            {
                bits.Fill(); // enough for two symbols
            }
            const quint32 symbol = table.Decode(bits);
            if(symbol <= 1)
            {
                // The length of a run is a number written with the digits 1 and 2.
                runSize += runUnit << symbol;
                runUnit <<= 1;
                if(runSize > maxSize)
                {
                    ThrowDamaged();
                }
                continue;
            }
            if(runSize > 0)
            {
                if(runSize > maxSize - size)
                {
                    ThrowDamaged();
                }
                const quint8 value = order[0];
                this->byteCounts[value] += static_cast<quint32>(runSize);
                std::fill_n(links + size, runSize, quint32{ value });
                size += runSize;
                runSize = 0;
                runUnit = 1;
            }
            if(symbol == endSymbol)
            {
                isEnd = true;
                break;
            }
            if(size >= maxSize)
            {
                ThrowDamaged();
            }
            const quint8 value = MoveToFront(order, symbol - 1);
            this->byteCounts[value]++;
            links[size++] = value;
        }
    }
    if(!isEnd)
    {
        ThrowDamaged();
    }
    this->blockSize = size;
    reader = bits;
}

void NBzip2Block::Restore(quint32 origin, std::vector<quint8>& out)
{
    // Undo the Burrows-Wheeler transform. Each link gets the position of the next byte in its upper 24 bits.
    std::array<quint32, 256> starts;
    quint32 sum = 0;
    for(size_t value = 0; value < starts.size(); value++)
    {
        starts[value] = sum;
        sum += this->byteCounts[value];
    }
    quint32* links = this->links.data();
    const quint32 size = static_cast<quint32>(this->blockSize);
    for(quint32 index = 0; index < size; index++)
    {
        links[starts[links[index] & 0xFF]++] |= index << 8;
    }

    FollowLinks(links[origin] >> 8);

    // Undo the first run-length step.
    size_t outSize = out.size();
    size_t runLength = 0;
    quint32 previous = 256;             // no byte
    size_t spareSize = MAX_REPEAT * 16; // room for repeats, besides one byte for each link
    out.resize(outSize + size + spareSize);
    quint8* data = out.data();
    size_t left = size;
    size_t path = 0;
    while(left > 0)
    {
        // Data that repeats itself makes several circles of links. Then the first one is used again.
        const quint8* const start = this->pathData.get() + this->paths[path].start;
        const quint8* const end = start + std::min<size_t>(this->paths[path].size, left);
        left -= static_cast<size_t>(end - start);
        path = this->paths[path].next;
        for(const quint8* byte = start; byte < end; byte++)
        {
            const quint32 value = *byte;
            if(runLength == RUN_LENGTH)
            {
                if(value > spareSize) [[unlikely]]
                {
                    spareSize += out.size();
                    out.resize(out.size() * 2);
                    data = out.data();
                }
                std::memset(data + outSize, static_cast<int>(previous), value);
                outSize += value;
                spareSize -= value;
                runLength = 0;
                previous = 256;
                continue;
            }
            runLength = value == previous ? runLength + 1 : 1;
            previous = value;
            data[outSize++] = static_cast<quint8>(value);
        }
    }
    out.resize(outSize);
}

void NBzip2Block::FollowLinks(quint32 first)
{
    // The next link is almost never in the cache, so following them one by one would mostly be waiting. Instead the links are cut
    // into many paths, and several of them are followed at the same time. A path ends where another one starts.
    quint32* const links = this->links.data();
    const quint32 size = static_cast<quint32>(this->blockSize);
    const quint32 pathCount = std::min(MAX_PATHS, size);
    std::array<quint32, MAX_PATHS> firstLinks;
    for(quint32 path = 0; path < pathCount; path++)
    {
        // The data begins with the first path. The other ones start anywhere.
        quint32 position = path == 0 ? first : path * (size / pathCount);
        while((links[position] & PATH_MARK) != 0)
        {
            position = (position + 1) % size;
        }
        firstLinks[path] = links[position];
        links[position] = PATH_MARK | path;
    }
    if(this->pathCapacity < size)
    {
        this->pathData = std::make_unique_for_overwrite<quint8[]>(size_t{ LANE_COUNT } * size);
        this->pathCapacity = size;
    }

    // Every lane follows one path after another. All of them write one byte in each step.
    // Lanes without a path stay at one more link, which leads to itself.
    links[size] = size << 8;
    std::array<quint32, LANE_COUNT> current;
    std::array<quint32, LANE_COUNT> currentPaths{};
    quint32 nextPath = 0;
    quint32 activeCount = 0;
    const auto startPath = [&](quint32 lane, quint32 position)
    {
        current[lane] = links[size];
        if(nextPath < pathCount)
        {
            current[lane] = firstLinks[nextPath];
            currentPaths[lane] = nextPath;
            this->paths[nextPath].start = lane * size + position;
            nextPath++;
            activeCount++;
        }
    };
    for(quint32 lane = 0; lane < LANE_COUNT; lane++)
    {
        startPath(lane, 0);
    }
    quint8* const data = this->pathData.get();
    for(quint32 position = 0; activeCount > 0; position++)
    {
#pragma GCC unroll 16
        for(quint32 lane = 0; lane < LANE_COUNT; lane++)
        {
            data[size_t{ lane } * size + position] = static_cast<quint8>(current[lane]);
            const quint32 link = links[current[lane] >> 8];
            current[lane] = link;
            if((link & PATH_MARK) != 0) [[unlikely]]
            {
                NPath& path = this->paths[currentPaths[lane]];
                path.size = lane * size + position + 1 - path.start;
                path.next = link & ~PATH_MARK;
                activeCount--;
                startPath(lane, position + 1);
            }
        }
    }
}

}
