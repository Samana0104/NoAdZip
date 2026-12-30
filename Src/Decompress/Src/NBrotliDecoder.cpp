#include "NBrotliDecoder.h"

#include <QFile>

#include "NBrotliWords.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_STEP = 64 * 1024;
constexpr size_t LITERAL_SYMBOLS = 256;
constexpr size_t COMMAND_SYMBOLS = 704;
constexpr size_t COUNT_SYMBOLS = 26;
constexpr size_t LITERAL_CONTEXTS = 64;
constexpr size_t DISTANCE_CONTEXTS = 4;
constexpr quint32 NEAR_SYMBOLS = 16; // distances near one of the last four
constexpr quint32 NO_SWITCH = std::numeric_limits<quint32>::max();

struct NRange
{
    quint32 base = 0;
    unsigned extraBits = 0;
};

// Each range starts where the one before ends.
template <size_t SIZE>
constexpr std::array<NRange, SIZE> MakeRanges(quint32 first, const std::array<quint8, SIZE>& extraBits)
{
    std::array<NRange, SIZE> ranges{};
    for(size_t index = 0; index < SIZE; index++)
    {
        ranges[index] = { first, extraBits[index] };
        first += 1U << extraBits[index];
    }
    return ranges;
}

constexpr std::array INSERT_RANGES = MakeRanges<24>(0, { 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24 });
constexpr std::array COPY_RANGES = MakeRanges<24>(2, { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24 });
constexpr std::array COUNT_RANGES = MakeRanges<COUNT_SYMBOLS>(1, { 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24 });

// The lookup tables for contexts, from section 7.1
constexpr std::array<quint8, 128> TEXT_CONTEXTS{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 4, 0, 0,                 //
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,                 //
    8, 12, 16, 12, 12, 20, 12, 16, 24, 28, 12, 12, 32, 12, 36, 12,  //
    44, 44, 44, 44, 44, 44, 44, 44, 44, 44, 32, 32, 24, 40, 28, 12, //
    12, 48, 52, 52, 52, 48, 52, 52, 52, 48, 52, 52, 52, 52, 52, 48, //
    52, 52, 52, 52, 52, 48, 52, 52, 52, 52, 52, 24, 12, 28, 12, 12, //
    12, 56, 60, 60, 60, 56, 60, 60, 60, 56, 60, 60, 60, 60, 60, 56, //
    60, 60, 60, 60, 60, 56, 60, 60, 60, 60, 60, 24, 12, 28, 12, 0
};

// For the last byte in a text. Bytes from 128 on belong to letters outside of ASCII.
constexpr std::array<quint8, 256> LAST_TEXT = []
{
    std::array<quint8, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        const auto high = static_cast<quint8>(value >= 0xC0 ? 2 : 0);
        table[value] = value < TEXT_CONTEXTS.size() ? TEXT_CONTEXTS[value] : static_cast<quint8>((value & 1) | high);
    }
    return table;
}();

// For the byte before the last one
constexpr std::array<quint8, 256> SECOND_TEXT = []
{
    std::array<quint8, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        quint8 kind = 0;
        if(value >= 'a' && value <= 'z')
        {
            kind = 3;
        }
        else if((value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9') || value >= 0xE0)
        {
            kind = 2;
        }
        else if(value > ' ' && value < 0x7F)
        {
            kind = 1;
        }
        table[value] = kind;
    }
    return table;
}();

constexpr std::array<quint8, 256> SIGNED_SIZES = []
{
    constexpr std::array<size_t, 7> LIMITS{ 1, 16, 64, 128, 192, 240, 255 };
    std::array<quint8, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        for(const size_t limit : LIMITS)
        {
            table[value] += value >= limit ? 1 : 0;
        }
    }
    return table;
}();

QByteArray LoadDictionary()
{
    static const QByteArray WORDS = []
    {
        QFile file(QStringLiteral(":/Res/Data/brotli.bin"));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }();
    return WORDS;
}

constexpr size_t MIN_WORD = 4;
constexpr size_t MAX_WORD = 24;
constexpr std::array<quint8, MAX_WORD + 1> WORD_BITS{ 0, 0, 0, 0, 10, 10, 11, 11, 10, 10, 10, 10, 10, 9, 9, 8, 7, 7, 8, 7, 7, 6, 6, 5, 5 };

// Changes the letter at the start of text to upper case. This is only right for ASCII, but part of the format.
size_t MakeUpper(std::span<quint8> text)
{
    size_t size = 3;
    if(text[0] < 0xC0)
    {
        text[0] ^= text[0] >= 'a' && text[0] <= 'z' ? 0x20 : 0;
        size = 1;
    }
    else if(text[0] < 0xE0)
    {
        size = 2;
        if(text.size() > 1)
        {
            text[1] ^= 0x20;
        }
    }
    else if(text.size() > 2)
    {
        text[2] ^= 5;
    }
    const size_t count = std::min(size, text.size());
    return count;
}

}

NBrotliDecoder::NBrotliDecoder(NInputPtr input)
    : NWindowDecoder(0, MAX_STEP)
    , input(std::move(input))
    , bits(*this->input)
    , dictionary(LoadDictionary())
{
}

unsigned NBrotliDecoder::ReadWindowBits()
{
    constexpr unsigned DEFAULT_BITS = 16;
    this->bits.Fill();
    unsigned windowBits = DEFAULT_BITS;
    if(this->bits.Take(1) != 0)
    {
        const quint32 high = this->bits.Take(3);
        windowBits = 17 + high;
        if(high == 0)
        {
            const quint32 low = this->bits.Take(3);
            if(low == 1)
            {
                ThrowDamaged();
            }
            windowBits = low == 0 ? 17 : 8 + low;
        }
    }
    return windowBits;
}

size_t NBrotliDecoder::ReadCount()
{
    size_t count = 1;
    if(this->bits.Read(1) != 0)
    {
        const quint32 size = this->bits.Read(3);
        count = (size_t{ 1 } << size) + this->bits.Read(size) + 1;
    }
    return count;
}

void NBrotliDecoder::ReadSimpleTable(NLsbHuffmanTable& table, size_t symbolCount)
{
    constexpr std::array<std::array<quint8, 4>, 5> LENGTHS{ { { 0, 0, 0, 0 }, { 1, 1, 0, 0 }, { 1, 2, 2, 0 }, { 2, 2, 2, 2 }, { 1, 2, 3, 3 } } };
    const auto symbolBits = static_cast<unsigned>(std::bit_width(symbolCount - 1));
    const size_t used = this->bits.Read(2) + 1;
    std::array<quint32, 4> symbols{};
    for(size_t index = 0; index < used; index++)
    {
        symbols[index] = this->bits.Read(symbolBits);
        const bool isRepeated = std::find(symbols.begin(), symbols.begin() + static_cast<ptrdiff_t>(index), symbols[index]) != symbols.begin() + static_cast<ptrdiff_t>(index);
        if(symbols[index] >= symbolCount || isRepeated)
        {
            ThrowDamaged();
        }
    }
    if(used == 1)
    {
        table.SetSingle(static_cast<quint16>(symbols[0]));
        return;
    }
    const size_t kind = used - 1 + (used == symbols.size() ? this->bits.Read(1) : 0);
    std::vector<quint8> lengths(symbolCount);
    for(size_t index = 0; index < used; index++)
    {
        lengths[symbols[index]] = LENGTHS[kind][index];
    }
    table.Build(lengths);
}

void NBrotliDecoder::ReadComplexTable(NLsbHuffmanTable& table, size_t symbolCount, size_t skipped)
{
    constexpr quint32 REPEAT_LAST = 16;
    constexpr quint32 REPEAT_ZERO = 17;
    constexpr std::array<quint8, 18> ORDER{ 1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    struct NLengthCode
    {
        quint8 length;
        quint8 size;
    };
    constexpr std::array<NLengthCode, 16> LENGTH_CODES{ { { 0, 2 }, { 4, 2 }, { 3, 2 }, { 2, 3 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 1, 4 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 2, 3 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 5, 4 } } };

    std::array<quint8, ORDER.size()> preLengths{};
    constexpr quint32 FULL_SPACE = 32;
    quint32 space = 0;
    size_t used = 0;
    for(size_t index = skipped; index < ORDER.size() && space < FULL_SPACE; index++)
    {
        this->bits.Fill();
        const NLengthCode code = LENGTH_CODES[this->bits.Peek(4)];
        this->bits.Drop(code.size);
        preLengths[ORDER[index]] = code.length;
        if(code.length != 0)
        {
            space += FULL_SPACE >> code.length;
            used++;
        }
    }
    if(used == 0 || (used > 1 && space != FULL_SPACE))
    {
        ThrowDamaged();
    }
    NLsbHuffmanTable preTable;
    if(used == 1)
    {
        preTable.SetSingle(static_cast<quint16>(std::ranges::find_if(preLengths, [](quint8 length)
                                                                     {
                                                                         return length != 0;
                                                                     }) -
                                                preLengths.begin()));
    }
    else
    {
        preTable.Build(preLengths);
    }

    // Repeat codes in a row count together, so a repeat only ends with the next other code.
    constexpr quint32 FULL_CODE_SPACE = 1U << 15;
    std::vector<quint8> lengths(symbolCount);
    size_t index = 0;
    quint32 codeSpace = 0;
    quint8 lastLength = 8;
    quint32 repeatCode = 0;
    size_t repeat = 0;
    while(index < symbolCount && codeSpace < FULL_CODE_SPACE)
    {
        this->bits.Fill();
        const quint32 symbol = preTable.Decode(this->bits);
        if(symbol < REPEAT_LAST)
        {
            repeatCode = 0;
            lengths[index++] = static_cast<quint8>(symbol);
            if(symbol != 0)
            {
                lastLength = static_cast<quint8>(symbol);
                codeSpace += FULL_CODE_SPACE >> symbol;
            }
            continue;
        }
        const unsigned extraBits = symbol == REPEAT_ZERO ? 3 : 2;
        const size_t oldRepeat = symbol == repeatCode ? repeat : 0;
        repeatCode = symbol;
        repeat = (oldRepeat > 0 ? (oldRepeat - 2) << extraBits : 0) + this->bits.Take(extraBits) + 3;
        const size_t added = repeat - oldRepeat;
        if(added > symbolCount - index)
        {
            ThrowDamaged();
        }
        if(symbol == REPEAT_LAST)
        {
            std::fill_n(lengths.begin() + static_cast<ptrdiff_t>(index), added, lastLength);
            codeSpace += static_cast<quint32>(added) * (FULL_CODE_SPACE >> lastLength);
        }
        index += added;
    }
    if(codeSpace != FULL_CODE_SPACE)
    {
        ThrowDamaged();
    }
    table.Build(lengths);
}

void NBrotliDecoder::ReadTable(NLsbHuffmanTable& table, size_t symbolCount)
{
    constexpr quint32 SIMPLE = 1;
    const quint32 kind = this->bits.Read(2);
    if(kind == SIMPLE)
    {
        ReadSimpleTable(table, symbolCount);
    }
    else
    {
        ReadComplexTable(table, symbolCount, kind);
    }
}

quint32 NBrotliDecoder::ReadSwitchSize(const NSwitch& target)
{
    this->bits.Fill();
    const NRange range = COUNT_RANGES[target.countCodes.Decode(this->bits)];
    return range.base + this->bits.Read(range.extraBits);
}

void NBrotliDecoder::ReadSwitch(NSwitch& target)
{
    target.typeCount = ReadCount();
    target.type = 0;
    target.previousType = 1;
    target.left = NO_SWITCH;
    if(target.typeCount > 1)
    {
        ReadTable(target.typeCodes, target.typeCount + 2);
        ReadTable(target.countCodes, COUNT_SYMBOLS);
        target.left = ReadSwitchSize(target);
    }
}

void NBrotliDecoder::NextType(NSwitch& target)
{
    if(target.typeCount == 1)
    {
        target.left = NO_SWITCH;
        return;
    }
    this->bits.Fill();
    const quint32 symbol = target.typeCodes.Decode(this->bits);
    size_t next = 0;
    switch(symbol)
    {
    case 0:
        next = target.previousType;
        break;
    case 1:
        next = (target.type + 1) % target.typeCount;
        break;
    default:
        next = symbol - 2;
        break;
    }
    if(next >= target.typeCount)
    {
        ThrowDamaged();
    }
    target.previousType = target.type;
    target.type = next;
    target.left = ReadSwitchSize(target);
}

void NBrotliDecoder::ReadContextMap(std::vector<quint8>& map, size_t& tableCount)
{
    std::ranges::fill(map, quint8{ 0 });
    tableCount = ReadCount();
    if(tableCount == 1)
    {
        return;
    }
    const quint32 maxRunBits = this->bits.Read(1) != 0 ? this->bits.Read(4) + 1 : 0;
    NLsbHuffmanTable table;
    ReadTable(table, tableCount + maxRunBits);
    size_t index = 0;
    while(index < map.size())
    {
        this->bits.Fill();
        const quint32 symbol = table.Decode(this->bits);
        if(symbol == 0 || symbol > maxRunBits)
        {
            map[index++] = static_cast<quint8>(symbol == 0 ? 0 : symbol - maxRunBits);
        }
        else
        {
            const size_t zeros = (size_t{ 1 } << symbol) + this->bits.Read(symbol);
            if(zeros > map.size() - index)
            {
                ThrowDamaged();
            }
            index += zeros;
        }
    }
    if(this->bits.Read(1) != 0)
    {
        // The values are positions in a list where the last used value moves to the front.
        std::array<quint8, 256> recent{};
        std::iota(recent.begin(), recent.end(), quint8{ 0 });
        for(quint8& value : map)
        {
            const auto position = recent.begin() + value;
            value = *position;
            std::copy_backward(recent.begin(), position, position + 1);
            recent.front() = value;
        }
    }
}

void NBrotliDecoder::ReadCodes()
{
    ReadSwitch(this->literalSwitch);
    ReadSwitch(this->commandSwitch);
    ReadSwitch(this->distanceSwitch);
    this->postfixBits = this->bits.Read(2);
    this->directCount = this->bits.Read(4) << this->postfixBits;
    this->literalModes.resize(this->literalSwitch.typeCount);
    for(NContextMode& mode : this->literalModes)
    {
        mode = static_cast<NContextMode>(this->bits.Read(2));
    }
    size_t literalCount = 1;
    size_t distanceCount = 1;
    this->literalMap.resize(this->literalSwitch.typeCount * LITERAL_CONTEXTS);
    ReadContextMap(this->literalMap, literalCount);
    this->distanceMap.resize(this->distanceSwitch.typeCount * DISTANCE_CONTEXTS);
    ReadContextMap(this->distanceMap, distanceCount);

    this->literalTables.resize(literalCount);
    this->commandTables.resize(this->commandSwitch.typeCount);
    this->distanceTables.resize(distanceCount);
    for(NLsbHuffmanTable& table : this->literalTables)
    {
        ReadTable(table, LITERAL_SYMBOLS);
    }
    for(NLsbHuffmanTable& table : this->commandTables)
    {
        ReadTable(table, COMMAND_SYMBOLS);
    }
    constexpr size_t FAR_SYMBOLS = 48;
    for(NLsbHuffmanTable& table : this->distanceTables)
    {
        ReadTable(table, NEAR_SYMBOLS + this->directCount + (FAR_SYMBOLS << this->postfixBits));
    }
}

void NBrotliDecoder::ReadBlockHeader()
{
    constexpr quint32 NO_DATA = 3;
    this->bits.CheckEnd();
    if(this->isLastBlock)
    {
        this->bits.AlignToByte();
        this->isFinished = true;
        return;
    }
    this->isLastBlock = this->bits.Read(1) != 0;
    if(this->isLastBlock && this->bits.Read(1) != 0)
    {
        return; // empty
    }
    const quint32 sizeKind = this->bits.Read(2);
    if(sizeKind == NO_DATA)
    {
        const bool isReserved = this->bits.Read(1) != 0;
        const quint32 sizeBytes = this->bits.Read(2);
        const quint32 size = sizeBytes > 0 ? this->bits.Read(sizeBytes * 8) + 1 : 0;
        if(isReserved)
        {
            ThrowDamaged();
        }
        this->bits.AlignToByte();
        this->input->Skip(size);
        return;
    }
    this->blockLeft = this->bits.Read((sizeKind + 4) * 4) + size_t{ 1 };
    if(!this->isLastBlock && this->bits.Read(1) != 0)
    {
        this->bits.AlignToByte();
        this->state = NState::STORED;
        return;
    }
    ReadCodes();
    this->state = NState::COMMAND;
}

void NBrotliDecoder::Count(size_t size)
{
    this->produced += size;
    this->blockLeft -= size;
}

void NBrotliDecoder::ReadCommand()
{
    struct NCell
    {
        quint8 insert;
        quint8 copy;
    };
    constexpr quint32 SAME_DISTANCE_LIMIT = 128;
    constexpr std::array<NCell, 11> CELLS{ { { 0, 0 }, { 0, 8 }, { 0, 0 }, { 0, 8 }, { 8, 0 }, { 8, 8 }, { 0, 16 }, { 16, 0 }, { 8, 16 }, { 16, 8 }, { 16, 16 } } };
    this->bits.CheckEnd();
    if(this->commandSwitch.left == 0)
    {
        NextType(this->commandSwitch);
    }
    this->commandSwitch.left--;
    this->bits.Fill();
    const quint32 symbol = this->commandTables[this->commandSwitch.type].Decode(this->bits);
    const NCell cell = CELLS[symbol >> 6];
    const NRange insertRange = INSERT_RANGES[cell.insert + ((symbol >> 3) & 7)];
    const NRange copyRange = COPY_RANGES[cell.copy + (symbol & 7)];
    this->insertLeft = insertRange.base + this->bits.Read(insertRange.extraBits);
    this->copyLeft = copyRange.base + this->bits.Read(copyRange.extraBits);
    this->isSameDistance = symbol < SAME_DISTANCE_LIMIT;
    if(this->insertLeft > this->blockLeft)
    {
        ThrowDamaged();
    }
    this->state = this->insertLeft > 0 ? NState::LITERALS : NState::DISTANCE;
}

void NBrotliDecoder::DecodeLiterals()
{
    if(this->literalSwitch.left == 0)
    {
        NextType(this->literalSwitch);
    }
    const size_t room = this->writeLimit + MAX_STEP - this->writePos;
    const size_t size = std::min({ this->insertLeft, static_cast<size_t>(this->literalSwitch.left), room });
    const quint8* const map = this->literalMap.data() + this->literalSwitch.type * LITERAL_CONTEXTS;
    quint8* out = this->window + this->writePos;
    quint8 last = this->produced > 0 ? out[-1] : 0;
    quint8 second = this->produced > 1 ? out[-2] : 0;
    const quint8* const end = out + size;
    const auto decode = [&](const auto getContext)
    {
        while(out < end)
        {
            this->bits.Fill();
            const NLsbHuffmanTable& table = this->literalTables[map[getContext()]];
            second = last;
            last = static_cast<quint8>(table.Decode(this->bits));
            *out++ = last;
        }
    };
    switch(this->literalModes[this->literalSwitch.type])
    {
    case NContextMode::LOW_BITS:
        decode([&]
               {
                   return last & 0x3F;
               });
        break;
    case NContextMode::HIGH_BITS:
        decode([&]
               {
                   return last >> 2;
               });
        break;
    case NContextMode::TEXT:
        decode([&]
               {
                   return LAST_TEXT[last] | SECOND_TEXT[second];
               });
        break;
    case NContextMode::SIGNED:
        decode([&]
               {
                   return (SIGNED_SIZES[last] << 3) | SIGNED_SIZES[second];
               });
        break;
    }
    this->writePos += size;
    this->insertLeft -= size;
    this->literalSwitch.left -= static_cast<quint32>(size);
    Count(size);
    if(this->insertLeft == 0)
    {
        this->state = NState::DISTANCE;
    }
}

size_t NBrotliDecoder::GetNearDistance(quint32 symbol) const
{
    if(symbol < this->distances.size())
    {
        return this->distances[symbol];
    }
    const quint32 kind = symbol - static_cast<quint32>(this->distances.size());
    constexpr quint32 KINDS_FOR_EACH = 6;
    const size_t base = this->distances[kind / KINDS_FOR_EACH];
    const size_t change = kind % KINDS_FOR_EACH / 2 + 1;
    const bool isLess = kind % 2 == 0;
    if(isLess && base <= change)
    {
        ThrowDamaged();
    }
    return isLess ? base - change : base + change;
}

void NBrotliDecoder::ReadDistance()
{
    quint32 symbol = 0;
    if(!this->isSameDistance)
    {
        if(this->distanceSwitch.left == 0)
        {
            NextType(this->distanceSwitch);
        }
        this->distanceSwitch.left--;
        const size_t context = std::min(this->copyLeft - 2, DISTANCE_CONTEXTS - 1);
        const size_t table = this->distanceMap[this->distanceSwitch.type * DISTANCE_CONTEXTS + context];
        this->bits.Fill();
        symbol = this->distanceTables[table].Decode(this->bits);
    }
    if(symbol < NEAR_SYMBOLS)
    {
        this->distance = GetNearDistance(symbol);
    }
    else if(symbol < NEAR_SYMBOLS + this->directCount)
    {
        this->distance = symbol - NEAR_SYMBOLS + 1;
    }
    else
    {
        const quint32 value = symbol - NEAR_SYMBOLS - this->directCount;
        const quint32 high = value >> this->postfixBits;
        const quint32 low = value & ((1U << this->postfixBits) - 1);
        const unsigned extraBits = 1 + (high >> 1);
        const size_t offset = ((size_t{ 2 } + (high & 1)) << extraBits) - 4;
        this->distance = ((offset + this->bits.Read(extraBits)) << this->postfixBits) + low + this->directCount + 1;
    }

    const size_t maxDistance = static_cast<size_t>(std::min<quint64>(this->windowSize, this->produced));
    if(this->distance > maxDistance)
    {
        WriteWord(this->distance - maxDistance - 1);
        this->state = NState::COMMAND;
        return;
    }
    if(symbol != 0)
    {
        std::copy_backward(this->distances.begin(), this->distances.end() - 1, this->distances.end());
        this->distances.front() = this->distance;
    }
    if(this->copyLeft > this->blockLeft)
    {
        ThrowDamaged();
    }
    this->state = NState::COPY;
}

void NBrotliDecoder::WriteWord(size_t wordId)
{
    const size_t length = this->copyLeft;
    if(length < MIN_WORD || length > MAX_WORD || WORD_BITS[length] == 0)
    {
        ThrowDamaged();
    }
    size_t offset = 0;
    for(size_t shorter = MIN_WORD; shorter < length; shorter++)
    {
        offset += shorter << WORD_BITS[shorter];
    }
    offset += (wordId & ((size_t{ 1 } << WORD_BITS[length]) - 1)) * length;
    const size_t formId = wordId >> WORD_BITS[length];
    if(formId >= BROTLI_FORMS.size() || offset + length > static_cast<size_t>(this->dictionary.size()))
    {
        ThrowDamaged();
    }

    const NBrotliForm& form = BROTLI_FORMS[formId];
    quint8* const start = this->window + this->writePos;
    quint8* out = start;
    const auto append = [&out](const char* text, size_t size)
    {
        std::memcpy(out, text, size);
        out += size;
    };
    append(form.prefix, std::strlen(form.prefix));
    const size_t cutSize = std::min<size_t>(form.cutSize, length);
    const char* word = this->dictionary.constData() + offset + (form.change == NBrotliChange::CUT_FRONT ? cutSize : 0);
    const std::span<quint8> text(out, length - cutSize);
    append(word, text.size());
    if(form.change == NBrotliChange::UPPER_FIRST)
    {
        static_cast<void>(MakeUpper(text));
    }
    else if(form.change == NBrotliChange::UPPER_ALL)
    {
        size_t pos = 0;
        while(pos < text.size())
        {
            pos += MakeUpper(text.subspan(pos));
        }
    }
    append(form.suffix, std::strlen(form.suffix));
    const size_t size = static_cast<size_t>(out - start);
    if(size > this->blockLeft)
    {
        ThrowDamaged();
    }
    this->writePos += size;
    Count(size);
}

void NBrotliDecoder::Decode()
{
    if(this->windowSize == 0)
    {
        constexpr size_t RESERVED = 16;
        this->windowSize = (size_t{ 1 } << ReadWindowBits()) - RESERVED;
        ResetWindow(this->windowSize, MAX_STEP);
        return; // the window has no room yet
    }
    while(this->writePos < this->writeLimit && !this->isFinished)
    {
        if(this->blockLeft == 0)
        {
            this->state = NState::BLOCK_HEADER;
        }
        const size_t room = this->writeLimit + MAX_STEP - this->writePos;
        switch(this->state)
        {
        case NState::BLOCK_HEADER:
            ReadBlockHeader();
            break;
        case NState::STORED:
        {
            const size_t size = std::min(room, this->blockLeft);
            this->input->ReadExact(this->window + this->writePos, size);
            this->writePos += size;
            Count(size);
            break;
        }
        case NState::COMMAND:
            ReadCommand();
            break;
        case NState::LITERALS:
            DecodeLiterals();
            break;
        case NState::DISTANCE:
            ReadDistance();
            break;
        case NState::COPY:
        {
            const size_t size = std::min(room, this->copyLeft);
            CopyMatch(this->distance, size);
            this->copyLeft -= size;
            Count(size);
            this->state = this->copyLeft == 0 ? NState::COMMAND : NState::COPY;
            break;
        }
        }
    }
}

}
