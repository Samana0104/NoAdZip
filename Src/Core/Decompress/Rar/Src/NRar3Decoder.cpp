#include "NRar3Decoder.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NRarTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_MATCH = 300;

constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 SYMBOL_BLOCK_END = 256;
constexpr quint32 SYMBOL_FILTER = 257;
constexpr quint32 SYMBOL_REPEAT = 258; // the last match again
constexpr quint32 SYMBOL_LAST_DISTANCE = 259;
constexpr quint32 SYMBOL_SHORT_MATCH = 263;
constexpr quint32 SYMBOL_MATCH = 271;

struct NKnownProgram
{
    size_t size;
    quint32 crc;
    NRarFilterKind kind;
};

constexpr std::array<NKnownProgram, 6> KNOWN_PROGRAMS{ {
    { 53, 0xAD576887, NRarFilterKind::X86 },
    { 57, 0x3CD7E57E, NRarFilterKind::X86_WITH_JUMP },
    { 120, 0x3769893F, NRarFilterKind::ITANIUM },
    { 29, 0x0E06077D, NRarFilterKind::DELTA },
    { 149, 0x1C2C5DC8, NRarFilterKind::RGB },
    { 216, 0xBC85E701, NRarFilterKind::AUDIO },
} };

// Numbers in the description of a filter use 6 to 34 bits.
quint32 ReadFilterNumber(NMsbBitReader& reader)
{
    constexpr quint32 MIN_BYTE = 16;
    quint32 value = 0;
    switch(reader.Read(2))
    {
    case 0:
        value = reader.Read(4);
        break;
    case 1:
        value = reader.Read(8);
        if(value < MIN_BYTE)
        {
            value = 0xFFFFFF00 | (value << 4) | reader.Read(4); // small negative numbers
        }
        break;
    case 2:
        value = reader.Read(16);
        break;
    default:
        value = reader.Read(32);
        break;
    }
    return value;
}

}

NRar3Decoder::NRar3Decoder(quint64 windowSize)
    : NRarDecoder(windowSize, MAX_MATCH)
{
}

void NRar3Decoder::OnFileStart()
{
    this->isFileEnd = false;
    if(!this->hasTables)
    {
        ReadBlockStart();
    }
}

void NRar3Decoder::OnFileEnd()
{
    // The mark for the end of the file says whether the next file has its own tables.
    const size_t endPos = this->writePos;
    while(!this->isFileEnd && (this->isPpmd || !IsDataEnd()) && this->writePos == endPos)
    {
        const bool isGoingOn = this->isPpmd ? DecodePpmdSymbol() : DecodeSymbol();
        this->isFileEnd = !isGoingOn;
    }
    this->writePos = endPos;
}

void NRar3Decoder::ReadBlockStart()
{
    this->bits->AlignToByte();
    this->bits->Fill();
    this->isPpmd = this->bits->Peek(1) != 0;
    this->hasTables = !this->isPpmd;
    if(this->isPpmd)
    {
        this->bits->AlignToByte();
        StartPpmd();
    }
    else
    {
        ReadTables();
    }
}

void NRar3Decoder::StartPpmd()
{
    constexpr quint8 FLAG_RESET = 0x20;
    constexpr quint8 FLAG_ESCAPE = 0x40;
    constexpr quint32 ORDER_MASK = 0x1F;
    constexpr quint32 MAX_PLAIN_ORDER = 16;
    const quint8 flags = this->input->ReadU8();
    const bool isReset = (flags & FLAG_RESET) != 0;
    quint32 memorySize = isReset ? (quint32{ this->input->ReadU8() } + 1) << 20 : 0;
    if(IS_FUZZING && isReset)
    {
        memorySize = 1U << 20; // up to 256 MiB would make the fuzzer very slow
    }
    if((flags & FLAG_ESCAPE) != 0)
    {
        this->escape = this->input->ReadU8();
    }
    if(!isReset && !this->model.IsStarted())
    {
        ThrowDamaged();
    }
    this->range.emplace(*this->input);
    this->range->Start();
    if(isReset)
    {
        quint32 order = (flags & ORDER_MASK) + 1;
        order = order > MAX_PLAIN_ORDER ? MAX_PLAIN_ORDER + (order - MAX_PLAIN_ORDER) * 3 : order;
        if(order < NPpmd7Model::MIN_ORDER)
        {
            ThrowDamaged();
        }
        this->model.Start(order, memorySize);
    }
}

void NRar3Decoder::ReadTables()
{
    constexpr size_t SMALL_SYMBOLS = 20;
    constexpr quint32 LONGEST = 15;
    this->bits->Drop(1);
    const bool isKeeping = this->bits->Take(1) != 0; // the lengths are the difference to the last ones
    if(!isKeeping)
    {
        this->lengths.fill(0);
    }
    this->lastLowDistance = 0;
    this->lowDistanceRepeats = 0;

    std::array<quint8, SMALL_SYMBOLS> smallLengths{};
    size_t index = 0;
    while(index < smallLengths.size())
    {
        const quint32 length = this->bits->Read(4);
        const quint32 zeros = length == LONGEST ? this->bits->Read(4) : 0;
        if(zeros == 0)
        {
            smallLengths[index++] = static_cast<quint8>(length);
        }
        else
        {
            index += zeros + 2;
        }
    }
    NHuffmanTable<SMALL_SYMBOLS, 8, MAX_CODE_BITS> smallTable;
    smallTable.Build(smallLengths.data(), smallLengths.size());

    constexpr quint32 REPEAT_SHORT = 16;
    constexpr quint32 REPEAT_LONG = 17;
    constexpr quint32 ZEROS_SHORT = 18;
    index = 0;
    while(index < this->lengths.size())
    {
        this->bits->Fill();
        const quint32 symbol = smallTable.Decode(*this->bits);
        if(symbol < REPEAT_SHORT)
        {
            this->lengths[index] = (this->lengths[index] + symbol) & 0xF;
            index++;
            continue;
        }
        const bool isShort = symbol == REPEAT_SHORT || symbol == ZEROS_SHORT;
        const size_t count = std::min<size_t>(isShort ? this->bits->Take(3) + 3 : this->bits->Take(7) + 11, this->lengths.size() - index);
        quint8 value = 0;
        if(symbol <= REPEAT_LONG)
        {
            if(index == 0)
            {
                ThrowDamaged();
            }
            value = this->lengths[index - 1];
        }
        std::fill_n(this->lengths.begin() + static_cast<ptrdiff_t>(index), count, value);
        index += count;
    }
    const quint8* next = this->lengths.data();
    this->codeTable.Build(next, CODE_SYMBOLS);
    next += CODE_SYMBOLS;
    this->distanceTable.Build(next, DISTANCE_SYMBOLS);
    next += DISTANCE_SYMBOLS;
    this->lowDistanceTable.Build(next, LOW_DISTANCE_SYMBOLS);
    next += LOW_DISTANCE_SYMBOLS;
    this->lengthTable.Build(next, LENGTH_SYMBOLS);
}

bool NRar3Decoder::ReadBlockEnd()
{
    // 1: new tables follow. 00: the file ends, 01: and the next one has new tables.
    const bool isFileGoingOn = this->bits->Read(1) != 0;
    const bool isNewTable = isFileGoingOn || this->bits->Read(1) != 0;
    this->hasTables = !isNewTable;
    if(isFileGoingOn)
    {
        ReadBlockStart();
    }
    return isFileGoingOn;
}

void NRar3Decoder::DecodeUntil(size_t stopPos)
{
    while(this->writePos < stopPos && !this->isFileEnd)
    {
        if(IsDataEnd() && !this->isPpmd) [[unlikely]]
        {
            break;
        }
        const bool isGoingOn = this->isPpmd ? DecodePpmdSymbol() : DecodeSymbol();
        this->isFileEnd = !isGoingOn;
    }
}

void NRar3Decoder::PushDistance(size_t distance)
{
    this->lastDistances = { distance, this->lastDistances[0], this->lastDistances[1], this->lastDistances[2] };
}

inline size_t NRar3Decoder::ReadDistance()
{
    constexpr quint32 FIRST_WITH_LOW_CODE = 10;
    constexpr quint32 LOW_BITS = 4;
    constexpr quint32 LOW_REPEAT = 16;
    constexpr unsigned REPEAT_COUNT = 15;
    const quint32 symbol = this->distanceTable.Decode(*this->bits);
    const NRarRange range = NRarTables::DISTANCES[symbol];
    size_t distance = size_t{ range.base } + 1;
    this->bits->Fill();
    if(symbol >= FIRST_WITH_LOW_CODE)
    {
        // The lowest four bits have a code of their own.
        if(range.extraBits > LOW_BITS)
        {
            distance += size_t{ this->bits->Take(range.extraBits - LOW_BITS) } << LOW_BITS;
        }
        if(this->lowDistanceRepeats > 0)
        {
            this->lowDistanceRepeats--;
        }
        else
        {
            const quint32 low = this->lowDistanceTable.Decode(*this->bits);
            if(low == LOW_REPEAT)
            {
                this->lowDistanceRepeats = REPEAT_COUNT;
            }
            else
            {
                this->lastLowDistance = low;
            }
        }
        distance += this->lastLowDistance;
    }
    else if(range.extraBits > 0)
    {
        distance += this->bits->Take(range.extraBits);
    }
    return distance;
}

inline bool NRar3Decoder::DecodeSymbol()
{
    constexpr size_t FAR_DISTANCE = 0x2000;
    constexpr size_t FARTHER_DISTANCE = 0x40000;
    this->bits->Fill();
    const quint32 symbol = this->codeTable.Decode(*this->bits);
    bool isGoingOn = true;
    if(symbol < BYTE_VALUES)
    {
        this->window[this->writePos++] = static_cast<quint8>(symbol);
    }
    else if(symbol >= SYMBOL_MATCH)
    {
        const NRarRange range = NRarTables::LENGTHS[symbol - SYMBOL_MATCH];
        size_t length = range.base + 3 + (range.extraBits > 0 ? this->bits->Take(range.extraBits) : 0);
        const size_t distance = ReadDistance();
        length += (distance >= FAR_DISTANCE ? 1 : 0) + (distance >= FARTHER_DISTANCE ? 1 : 0);
        PushDistance(distance);
        this->lastLength = length;
        CopyMatch(distance, length);
    }
    else if(symbol == SYMBOL_BLOCK_END)
    {
        isGoingOn = ReadBlockEnd();
    }
    else if(symbol == SYMBOL_FILTER)
    {
        ReadFilter([this]
                   {
                       const quint8 value = static_cast<quint8>(this->bits->Read(8));
                       return value;
                   });
    }
    else if(symbol == SYMBOL_REPEAT)
    {
        if(this->lastLength != 0)
        {
            CopyMatch(this->lastDistances[0], this->lastLength);
        }
    }
    else if(symbol < SYMBOL_SHORT_MATCH)
    {
        const size_t index = symbol - SYMBOL_LAST_DISTANCE;
        const size_t distance = this->lastDistances[index];
        for(size_t place = index; place > 0; place--)
        {
            this->lastDistances[place] = this->lastDistances[place - 1];
        }
        this->lastDistances[0] = distance;
        const NRarRange range = NRarTables::LENGTHS[this->lengthTable.Decode(*this->bits)];
        this->lastLength = range.base + 2 + (range.extraBits > 0 ? this->bits->Take(range.extraBits) : 0);
        CopyMatch(distance, this->lastLength);
    }
    else
    {
        const NRarRange range = NRarTables::SHORT_DISTANCES[symbol - SYMBOL_SHORT_MATCH];
        const size_t distance = range.base + 1 + this->bits->Take(range.extraBits);
        PushDistance(distance);
        this->lastLength = 2;
        CopyMatch(distance, this->lastLength);
    }
    return isGoingOn;
}

quint8 NRar3Decoder::ReadPpmdByte()
{
    const int symbol = this->model.DecodeSymbol(*this->range);
    if(symbol < 0)
    {
        ThrowDamaged();
    }
    return static_cast<quint8>(symbol);
}

bool NRar3Decoder::DecodePpmdSymbol()
{
    enum class NEscape : quint8
    {
        BLOCK_END = 0,
        FILE_END = 2,
        FILTER = 3,
        MATCH = 4,
        REPEATED_BYTE = 5
    };
    constexpr size_t MIN_FAR_LENGTH = 32;
    constexpr size_t MIN_REPEAT = 4;
    const quint8 symbol = ReadPpmdByte();
    if(symbol != this->escape) [[likely]]
    {
        this->window[this->writePos++] = symbol;
        return true;
    }

    bool isGoingOn = true;
    switch(static_cast<NEscape>(ReadPpmdByte()))
    {
    case NEscape::BLOCK_END:
        ReadBlockStart();
        break;
    case NEscape::FILE_END:
        isGoingOn = false;
        break;
    case NEscape::FILTER:
        ReadFilter([this]
                   {
                       const quint8 value = ReadPpmdByte();
                       return value;
                   });
        break;
    case NEscape::MATCH:
    {
        size_t distance = 0;
        for(int index = 0; index < 3; index++)
        {
            distance = (distance << 8) | ReadPpmdByte();
        }
        const size_t length = ReadPpmdByte() + MIN_FAR_LENGTH;
        CopyMatch(distance + 2, length);
        break;
    }
    case NEscape::REPEATED_BYTE:
        CopyMatch(1, ReadPpmdByte() + MIN_REPEAT);
        break;
    default:
        this->window[this->writePos++] = symbol;
        break;
    }
    return isGoingOn;
}

void NRar3Decoder::ReadFilter(const std::function<quint8()>& readByte)
{
    const quint8 flags = readByte();
    size_t size = (flags & 7) + 1U;
    if(size == 7)
    {
        size = readByte() + size_t{ 7 };
    }
    else if(size == 8)
    {
        size = size_t{ readByte() } << 8;
        size |= readByte();
    }
    std::vector<quint8> data(size);
    std::ranges::generate(data, readByte);
    ParseFilter(flags, data);
}

void NRar3Decoder::ParseFilter(quint8 flags, const std::vector<quint8>& data)
{
    constexpr quint8 FLAG_PROGRAM = 0x80;
    constexpr quint8 FLAG_START = 0x40;
    constexpr quint8 FLAG_SIZE = 0x20;
    constexpr quint8 FLAG_REGISTERS = 0x10;
    constexpr quint32 START_OFFSET = 258;
    constexpr size_t REGISTER_COUNT = 7;
    constexpr size_t MAX_PROGRAMS = 1024;
    constexpr quint32 MAX_PROGRAM_SIZE = 0x10000;
    constexpr quint32 MAX_BLOCK_SIZE = 0x3C000; // the memory of the virtual machine

    const NInputPtr filterInput = MakeInput(std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()))));
    NMsbBitReader reader(*filterInput);
    size_t index = this->lastProgram;
    if((flags & FLAG_PROGRAM) != 0)
    {
        index = ReadFilterNumber(reader);
        if(index == 0)
        {
            this->programs.clear();
            this->filters.clear();
        }
        else
        {
            index--;
        }
    }
    if(index > this->programs.size() || index >= MAX_PROGRAMS)
    {
        ThrowDamaged();
    }
    this->lastProgram = index;
    const bool isNew = index == this->programs.size();
    if(isNew)
    {
        this->programs.emplace_back();
    }
    NProgram& program = this->programs[index];

    NRarFilter filter;
    filter.start = ReadFilterNumber(reader) + ((flags & FLAG_START) != 0 ? START_OFFSET : 0);
    if((flags & FLAG_SIZE) != 0)
    {
        program.blockSize = ReadFilterNumber(reader);
    }
    filter.size = program.blockSize;
    std::array<quint32, REGISTER_COUNT> registers{};
    if((flags & FLAG_REGISTERS) != 0)
    {
        const quint32 mask = reader.Read(REGISTER_COUNT);
        for(size_t number = 0; number < registers.size(); number++)
        {
            registers[number] = (mask & (1U << number)) != 0 ? ReadFilterNumber(reader) : 0;
        }
    }
    if(isNew)
    {
        const quint32 size = ReadFilterNumber(reader);
        if(size == 0 || size > MAX_PROGRAM_SIZE)
        {
            ThrowDamaged();
        }
        std::vector<quint8> code(size);
        for(quint8& value : code)
        {
            value = static_cast<quint8>(reader.Read(8));
        }
        const quint32 crc = NCrc32::Update(0, code.data(), code.size());
        for(const NKnownProgram& known : KNOWN_PROGRAMS)
        {
            if(known.size == size && known.crc == crc)
            {
                program.kind = known.kind;
            }
        }
    }
    if(!program.kind)
    {
        ThrowUnsupported(QStringLiteral("RAR VM"));
    }
    if(filter.size > MAX_BLOCK_SIZE)
    {
        ThrowDamaged();
    }
    filter.kind = *program.kind;
    filter.channels = registers[0];
    filter.rowSize = registers[0];
    filter.redPos = registers[1];
    AddFilter(filter);
}

}
