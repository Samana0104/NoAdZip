#include "NBrotliDecoder.h"

#include <QFile>

#include "NBrotliTables.h"
#include "NBrotliWords.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_STEP = 64 * 1024;
constexpr quint32 NO_SWITCH = std::numeric_limits<quint32>::max();

constexpr std::array COUNT_RANGES = MakeBrotliRanges<BROTLI_COUNTS>(1, { 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24 });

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

// The two last bytes of the output choose the context of a literal: one table for the last byte, one for the byte before.
struct NContextTables
{
    std::array<quint8, 256> last{};
    std::array<quint8, 256> second{};
};

// In the order of NContextMode
constexpr std::array<NContextTables, 4> CONTEXT_TABLES = []
{
    std::array<NContextTables, 4> tables{};
    for(size_t value = 0; value < 256; value++)
    {
        tables[0].last[value] = value & 0x3F;
        tables[1].last[value] = static_cast<quint8>(value >> 2);
        tables[3].last[value] = static_cast<quint8>(SIGNED_SIZES[value] << 3);
        tables[3].second[value] = SIGNED_SIZES[value];
    }
    tables[2] = { BROTLI_LAST_TEXT, BROTLI_SECOND_TEXT };
    return tables;
}();

// How a command symbol is made up
struct NCommand
{
    NBrotliRange insert;
    NBrotliRange copy;
};

constexpr std::array<NCommand, BROTLI_COMMANDS> COMMANDS = []
{
    struct NCell
    {
        quint8 insert;
        quint8 copy;
    };
    constexpr std::array<NCell, 11> CELLS{ { { 0, 0 }, { 0, 8 }, { 0, 0 }, { 0, 8 }, { 8, 0 }, { 8, 8 }, { 0, 16 }, { 16, 0 }, { 8, 16 }, { 16, 8 }, { 16, 16 } } };
    std::array<NCommand, BROTLI_COMMANDS> commands{};
    for(size_t symbol = 0; symbol < commands.size(); symbol++)
    {
        const NCell cell = CELLS[symbol >> 6];
        commands[symbol] = { BROTLI_INSERT_RANGES[cell.insert + ((symbol >> 3) & 7)], BROTLI_COPY_RANGES[cell.copy + (symbol & 7)] };
    }
    return commands;
}();
constexpr quint32 SAME_DISTANCE_LIMIT = 128; // Commands below this use the last distance again.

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
    struct NLengthCode
    {
        quint8 length;
        quint8 size;
    };
    constexpr std::array<NLengthCode, 16> LENGTH_CODES{ { { 0, 2 }, { 4, 2 }, { 3, 2 }, { 2, 3 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 1, 4 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 2, 3 }, { 0, 2 }, { 4, 2 }, { 3, 2 }, { 5, 4 } } };

    std::array<quint8, BROTLI_ORDER.size()> preLengths{};
    constexpr quint32 FULL_SPACE = 32;
    quint32 space = 0;
    size_t used = 0;
    for(size_t index = skipped; index < BROTLI_ORDER.size() && space < FULL_SPACE; index++)
    {
        this->bits.Fill();
        const NLengthCode code = LENGTH_CODES[this->bits.Peek(4)];
        this->bits.Drop(code.size);
        preLengths[BROTLI_ORDER[index]] = code.length;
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
        if(symbol < BROTLI_REPEAT_LAST)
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
        const unsigned extraBits = symbol == BROTLI_REPEAT_ZERO ? 3 : 2;
        const size_t oldRepeat = symbol == repeatCode ? repeat : 0;
        repeatCode = symbol;
        repeat = (oldRepeat > 0 ? (oldRepeat - 2) << extraBits : 0) + this->bits.Take(extraBits) + 3;
        const size_t added = repeat - oldRepeat;
        if(added > symbolCount - index)
        {
            ThrowDamaged();
        }
        if(symbol == BROTLI_REPEAT_LAST)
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
    const NBrotliRange range = COUNT_RANGES[target.countCodes.Decode(this->bits)];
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
        ReadTable(target.countCodes, BROTLI_COUNTS);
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
    this->literalMap.resize(this->literalSwitch.typeCount * BROTLI_LITERAL_CONTEXTS);
    ReadContextMap(this->literalMap, literalCount);
    this->distanceMap.resize(this->distanceSwitch.typeCount * BROTLI_DISTANCE_CONTEXTS);
    ReadContextMap(this->distanceMap, distanceCount);

    this->literalTables.resize(literalCount);
    this->commandTables.resize(this->commandSwitch.typeCount);
    this->distanceTables.resize(distanceCount);
    for(NLsbHuffmanTable& table : this->literalTables)
    {
        ReadTable(table, BROTLI_LITERALS);
    }
    this->contextTables.resize(this->literalMap.size());
    std::ranges::transform(this->literalMap, this->contextTables.begin(), [this](quint8 table)
                           {
                               return &this->literalTables[table];
                           });
    this->plainTypes.resize(this->literalSwitch.typeCount);
    for(size_t type = 0; type < this->plainTypes.size(); type++)
    {
        const auto tables = std::span(this->literalMap).subspan(type * BROTLI_LITERAL_CONTEXTS, BROTLI_LITERAL_CONTEXTS);
        this->plainTypes[type] = std::ranges::count(tables, tables[0]) == static_cast<ptrdiff_t>(tables.size()) ? 1 : 0;
    }
    for(NLsbHuffmanTable& table : this->commandTables)
    {
        ReadTable(table, BROTLI_COMMANDS);
    }
    constexpr size_t FAR_SYMBOLS = 48;
    for(NLsbHuffmanTable& table : this->distanceTables)
    {
        ReadTable(table, BROTLI_NEAR_DISTANCES + this->directCount + (FAR_SYMBOLS << this->postfixBits));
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
    this->bits.CheckEnd();
    if(this->commandSwitch.left == 0)
    {
        NextType(this->commandSwitch);
    }
    this->commandSwitch.left--;
    this->bits.Fill();
    const quint32 symbol = this->commandTables[this->commandSwitch.type].Decode(this->bits);
    const NCommand& command = COMMANDS[symbol];
    this->insertLeft = command.insert.base + this->bits.Read(command.insert.extraBits);
    this->copyLeft = command.copy.base + this->bits.Read(command.copy.extraBits);
    this->isSameDistance = symbol < SAME_DISTANCE_LIMIT;
    if(this->insertLeft > this->blockLeft)
    {
        ThrowDamaged();
    }
    this->state = this->insertLeft > 0 ? NState::LITERALS : NState::DISTANCE;
}

inline void NBrotliDecoder::WriteLiterals(NLsbBitReader& reader, quint8* out, const quint8* end, quint64 before) const
{
    const size_t type = this->literalSwitch.type;
    const NLsbHuffmanTable* const* const tables = this->contextTables.data() + type * BROTLI_LITERAL_CONTEXTS;
    if(this->plainTypes[type] != 0)
    {
        // Every context has the same table.
        const NLsbHuffmanTable& table = *tables[0];
        constexpr ptrdiff_t STEP = NLsbBitReader::MIN_BITS / NLsbHuffmanTable::MAX_BITS;
        for(; end - out >= STEP; out += STEP)
        {
            reader.Fill();
            for(ptrdiff_t index = 0; index < STEP; index++)
            {
                out[index] = static_cast<quint8>(table.Decode(reader));
            }
        }
        reader.Fill();
        for(; out < end; out++)
        {
            *out = static_cast<quint8>(table.Decode(reader));
        }
        return;
    }
    const NContextTables& contexts = CONTEXT_TABLES[static_cast<size_t>(this->literalModes[type])];
    quint8 last = before > 0 ? out[-1] : 0;
    quint8 second = before > 1 ? out[-2] : 0;
    for(; out < end; out++)
    {
        reader.Fill();
        const NLsbHuffmanTable& table = *tables[contexts.last[last] | contexts.second[second]];
        second = last;
        last = static_cast<quint8>(table.Decode(reader));
        *out = last;
    }
}

void NBrotliDecoder::DecodeLiterals()
{
    if(this->literalSwitch.left == 0)
    {
        NextType(this->literalSwitch);
    }
    const size_t room = this->writeLimit + MAX_STEP - this->writePos;
    const size_t size = std::min({ this->insertLeft, static_cast<size_t>(this->literalSwitch.left), room });
    quint8* const out = this->window + this->writePos;
    NLsbBitReader reader = this->bits;
    WriteLiterals(reader, out, out + size, this->produced);
    this->bits = reader;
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

inline quint32 NBrotliDecoder::TakeDistanceSymbol(NLsbBitReader& reader, size_t copySize) const
{
    const size_t context = std::min(copySize - 2, BROTLI_DISTANCE_CONTEXTS - 1);
    const size_t table = this->distanceMap[this->distanceSwitch.type * BROTLI_DISTANCE_CONTEXTS + context];
    reader.Fill();
    const quint32 symbol = this->distanceTables[table].Decode(reader);
    return symbol;
}

inline size_t NBrotliDecoder::TakeDistance(NLsbBitReader& reader, quint32 symbol) const
{
    size_t result = 0;
    if(symbol < BROTLI_NEAR_DISTANCES)
    {
        result = GetNearDistance(symbol);
    }
    else if(symbol < BROTLI_NEAR_DISTANCES + this->directCount)
    {
        result = symbol - BROTLI_NEAR_DISTANCES + 1;
    }
    else
    {
        const quint32 value = symbol - BROTLI_NEAR_DISTANCES - this->directCount;
        const quint32 high = value >> this->postfixBits;
        const quint32 low = value & ((1U << this->postfixBits) - 1);
        const unsigned extraBits = 1 + (high >> 1);
        const size_t offset = ((size_t{ 2 } + (high & 1)) << extraBits) - 4;
        result = ((offset + reader.Take(extraBits)) << this->postfixBits) + low + this->directCount + 1;
    }
    return result;
}

inline void NBrotliDecoder::RememberDistance(size_t newDistance)
{
    this->distances = { newDistance, this->distances[0], this->distances[1], this->distances[2] };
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
        symbol = TakeDistanceSymbol(this->bits, this->copyLeft);
    }
    this->distance = TakeDistance(this->bits, symbol);

    const size_t maxDistance = static_cast<size_t>(std::min<quint64>(this->windowSize, this->produced));
    if(this->distance > maxDistance)
    {
        WriteWord(this->distance - maxDistance - 1);
        this->state = NState::COMMAND;
        return;
    }
    if(symbol != 0)
    {
        RememberDistance(this->distance);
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

// Decodes whole commands while they are simple. The other functions take over where this one stops.
void NBrotliDecoder::DecodeCommands()
{
    constexpr size_t MAX_SIZE = MAX_STEP / 2; // of each part of a command
    NLsbBitReader reader = this->bits;
    quint8* out = this->window + this->writePos;
    const quint8* const limit = this->window + this->writeLimit;
    const quint64 writtenBefore = this->produced - this->writePos; // more than the window holds
    const auto save = [&]
    {
        const size_t size = static_cast<size_t>(out - this->window) - this->writePos;
        this->bits = reader;
        this->writePos += size;
        Count(size);
    };
    while(out < limit && this->commandSwitch.left > 0)
    {
        const size_t left = this->blockLeft - (static_cast<size_t>(out - this->window) - this->writePos);
        if(left == 0)
        {
            break;
        }
        this->commandSwitch.left--;
        reader.Fill();
        const quint32 commandSymbol = this->commandTables[this->commandSwitch.type].Decode(reader);
        const NCommand& command = COMMANDS[commandSymbol];
        const size_t insertSize = command.insert.base + reader.Take(command.insert.extraBits);
        if(command.copy.extraBits > 0)
        {
            reader.Fill();
        }
        const size_t copySize = command.copy.base + reader.Take(command.copy.extraBits);
        const bool isSame = commandSymbol < SAME_DISTANCE_LIMIT;
        if(insertSize > std::min<size_t>(this->literalSwitch.left, MAX_SIZE) || copySize > MAX_SIZE || insertSize + copySize > left || (!isSame && this->distanceSwitch.left == 0)) [[unlikely]]
        {
            if(insertSize > left)
            {
                ThrowDamaged();
            }
            save();
            this->insertLeft = insertSize;
            this->copyLeft = copySize;
            this->isSameDistance = isSame;
            this->state = insertSize > 0 ? NState::LITERALS : NState::DISTANCE;
            return;
        }

        if(insertSize > 0)
        {
            WriteLiterals(reader, out, out + insertSize, writtenBefore + static_cast<quint64>(out - this->window));
            out += insertSize;
            this->literalSwitch.left -= static_cast<quint32>(insertSize);
        }
        quint32 symbol = 0;
        if(!isSame)
        {
            this->distanceSwitch.left--;
            symbol = TakeDistanceSymbol(reader, copySize);
        }
        const size_t newDistance = TakeDistance(reader, symbol);
        const size_t written = static_cast<size_t>(out - this->window);
        const size_t maxDistance = static_cast<size_t>(std::min<quint64>(this->windowSize, writtenBefore + written));
        if(newDistance > maxDistance)
        {
            save();
            this->bits.CheckEnd(); // A word can be empty, so the output does not limit how many there are.
            this->copyLeft = copySize;
            WriteWord(newDistance - maxDistance - 1);
            reader = this->bits;
            out = this->window + this->writePos;
            continue;
        }
        if(newDistance > written) [[unlikely]]
        {
            ThrowDamaged();
        }
        if(symbol != 0)
        {
            RememberDistance(newDistance);
        }
        CopyMatchTo(out, newDistance, copySize);
        out += copySize;
    }
    save();
    this->bits.CheckEnd();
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
            DecodeCommands();
            if(this->state == NState::COMMAND && this->blockLeft > 0 && this->writePos < this->writeLimit)
            {
                ReadCommand();
            }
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
