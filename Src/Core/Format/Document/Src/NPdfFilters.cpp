#include "NPdfFilters.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBrotliDecoder.h"
#include "NDocumentFiles.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;

void CheckSize(const qsizetype size)
{
    if(static_cast<quint64>(size) > NDocumentFiles::MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

// Reads until the end, or until the data is damaged.
[[nodiscard]] QByteArray ReadSome(NByteSource& decoder, bool& isDamaged)
{
    constexpr size_t STEP = 64 * 1024;
    QByteArray plain;
    try
    {
        size_t count = 0;
        do
        {
            const qsizetype size = plain.size();
            plain.resize(size + static_cast<qsizetype>(STEP));
            count = decoder.ReadFully(reinterpret_cast<quint8*>(plain.data()) + size, STEP);
            plain.resize(size + static_cast<qsizetype>(count));
            CheckSize(plain.size());
        } while(count == STEP);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() == NArchiveErrorKind::TOO_LARGE)
        {
            throw;
        }
        plain.chop(static_cast<qsizetype>(STEP));
        isDamaged = true;
    }
    return plain;
}

// Unpacks Deflate data up to the place where it is damaged. The normal decoder works in large steps and loses the last one.
class NSlowInflate final
{
public:
    explicit NSlowInflate(QByteArray data)
        : data(std::move(data))
    {
    }

    [[nodiscard]] QByteArray Run()
    {
        bool isLast = false;
        while(!isLast && !this->isAtEnd)
        {
            isLast = Read(1) != 0;
            const int kind = Read(2);
            if(kind == 0)
            {
                CopyStored();
            }
            else if(kind == 3 || !ReadCodes(kind == 2))
            {
                break;
            }
            else
            {
                Decode();
            }
        }
        return std::move(this->plain);
    }

private:
    static constexpr size_t MAX_BITS = 15;
    static constexpr int END_CODE = 256;

    struct NCodes
    {
        std::array<int, MAX_BITS + 1> counts{};
        std::vector<int> symbols;
    };

    [[nodiscard]] int Read(int size)
    {
        int value = 0;
        for(int bit = 0; bit < size; bit++)
        {
            const qsizetype byte = this->bitPos / BYTE_BITS;
            this->isAtEnd = this->isAtEnd || byte >= this->data.size();
            value |= this->isAtEnd ? 0 : (static_cast<quint8>(this->data[byte]) >> this->bitPos % BYTE_BITS & 1) << bit;
            this->bitPos++;
        }
        return value;
    }

    [[nodiscard]] static NCodes MakeCodes(std::span<const int> sizes)
    {
        NCodes codes;
        for(size_t size = 1; size <= MAX_BITS; size++)
        {
            for(size_t symbol = 0; symbol < sizes.size(); symbol++)
            {
                if(sizes[symbol] == static_cast<int>(size))
                {
                    codes.counts[size]++;
                    codes.symbols.push_back(static_cast<int>(symbol));
                }
            }
        }
        return codes;
    }

    // Returns -1 for bits that are no code.
    [[nodiscard]] int ReadSymbol(const NCodes& codes)
    {
        int code = 0;
        int first = 0;
        int index = 0;
        for(size_t size = 1; size <= MAX_BITS && !this->isAtEnd; size++)
        {
            code |= Read(1);
            const int count = codes.counts[size];
            if(code - count < first)
            {
                return this->isAtEnd ? -1 : codes.symbols[static_cast<size_t>(index + code - first)];
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        return -1;
    }

    void CopyStored()
    {
        constexpr int WORD_BITS = 16;
        this->bitPos = (this->bitPos + BYTE_BITS - 1) / BYTE_BITS * BYTE_BITS;
        const int size = Read(WORD_BITS);
        const int check = Read(WORD_BITS);
        this->isAtEnd = this->isAtEnd || (size ^ check) != 0xFFFF;
        if(!this->isAtEnd)
        {
            const QByteArray part = this->data.mid(this->bitPos / BYTE_BITS, size);
            this->plain += part;
            this->bitPos += qsizetype{ size } * BYTE_BITS;
        }
    }

    [[nodiscard]] bool ReadCodes(bool isOwn)
    {
        constexpr int LETTERS = 288;
        constexpr int DISTANCES = 30;
        std::vector<int> sizes;
        int letterCount = LETTERS;
        if(!isOwn)
        {
            for(int letter = 0; letter < LETTERS; letter++)
            {
                sizes.push_back(letter < 144 || letter >= 280 ? 8 : letter < 256 ? 9
                                                                                 : 7);
            }
            sizes.insert(sizes.end(), DISTANCES, 5);
        }
        else
        {
            constexpr std::array<size_t, 19> ORDER{ 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            letterCount = Read(5) + 257;
            const size_t count = static_cast<size_t>(letterCount + Read(5) + 1);
            const size_t sizeCount = static_cast<size_t>(Read(4) + 4);
            std::array<int, 19> sizeSizes{};
            for(size_t index = 0; index < sizeCount; index++)
            {
                sizeSizes[ORDER[index]] = Read(3);
            }
            const NCodes sizeCodes = MakeCodes(sizeSizes);
            while(sizes.size() < count)
            {
                const int symbol = ReadSymbol(sizeCodes);
                if(symbol < 0 || (symbol == 16 && sizes.empty()))
                {
                    return false;
                }
                if(symbol < 16)
                {
                    sizes.push_back(symbol);
                }
                else
                {
                    const int repeats = symbol == 16 ? Read(2) + 3 : symbol == 17 ? Read(3) + 3
                                                                                  : Read(7) + 11;
                    sizes.insert(sizes.end(), static_cast<size_t>(repeats), symbol == 16 ? sizes.back() : 0);
                }
            }
        }
        this->letters = MakeCodes(std::span(sizes).first(static_cast<size_t>(letterCount)));
        this->distances = MakeCodes(std::span(sizes).subspan(static_cast<size_t>(letterCount)));
        return true;
    }

    void Decode()
    {
        constexpr std::array<int, 29> LENGTHS{ 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        constexpr std::array<int, 29> LENGTH_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        constexpr int LAST_DISTANCE = 29;
        for(int symbol = ReadSymbol(this->letters); symbol != END_CODE; symbol = ReadSymbol(this->letters))
        {
            if(symbol < 0 || symbol >= END_CODE + 1 + static_cast<int>(LENGTHS.size()))
            {
                this->isAtEnd = true;
                return;
            }
            if(symbol < END_CODE)
            {
                this->plain += static_cast<char>(symbol);
                continue;
            }
            const size_t index = static_cast<size_t>(symbol - END_CODE - 1);
            const int length = LENGTHS[index] + Read(LENGTH_BITS[index]);
            const int place = ReadSymbol(this->distances);
            const int extra = place < 4 ? 0 : place / 2 - 1;
            const int distance = place < 0 || place > LAST_DISTANCE ? 0 : place < 4 ? place + 1
                                                                                    : ((2 + place % 2) << extra) + 1 + Read(extra);
            if(distance == 0 || distance > this->plain.size() || this->isAtEnd)
            {
                this->isAtEnd = true;
                return;
            }
            for(int byte = 0; byte < length; byte++)
            {
                this->plain += this->plain[this->plain.size() - distance];
            }
            CheckSize(this->plain.size());
        }
    }

    QByteArray data;
    qsizetype bitPos = 0;
    bool isAtEnd = false;
    NCodes letters;
    NCodes distances;
    QByteArray plain;
};

// The guess of the filters that PNG also has
[[nodiscard]] int Guess(const quint8 filter, const int left, const int up, const int corner)
{
    int guess = 0;
    switch(filter)
    {
    case 1:
        guess = left;
        break;
    case 2:
        guess = up;
        break;
    case 3:
        guess = (left + up) / 2;
        break;
    case 4:
    {
        const int toLeft = std::abs(up - corner);
        const int toUp = std::abs(left - corner);
        const int toCorner = std::abs(left + up - 2 * corner);
        guess = toLeft <= toUp && toLeft <= toCorner ? left : toUp <= toCorner ? up
                                                                               : corner;
        break;
    }
    default:
        break;
    }
    return guess;
}

}

NPdfData NPdfFilters::Unpack(QByteArray data, const NPdfValue& filters, const NPdfValue& settings)
{
    const bool isList = filters.GetKind() == NPdfKind::LIST;
    const std::span<const NPdfValue> names = isList ? filters.GetItems() : std::span(&filters, 1);
    NPdfData result{ .bytes = std::move(data), .filter = {}, .settings = {} };
    for(size_t index = 0; index < names.size() && result.filter.isEmpty(); index++)
    {
        const QByteArray& name = names[index].GetBytes();
        const std::span<const NPdfValue> items = settings.GetItems();
        const NPdfValue values = settings.GetKind() != NPdfKind::LIST ? settings : index < items.size() ? items[index]
                                                                                                        : NPdfValue();
        if(name == "FlateDecode" || name == "Fl")
        {
            result.bytes = UndoPredictor(UnpackDeflate(result.bytes), values);
        }
        else if(name == "LZWDecode" || name == "LZW")
        {
            result.bytes = UndoPredictor(UnpackLzw(result.bytes, values.Get("EarlyChange").GetInteger(1) != 0), values);
        }
        else if(name == "BrotliDecode")
        {
            NBrotliDecoder decoder(MakeInput(std::make_unique<NMemorySource>(result.bytes)));
            bool isDamaged = false;
            result.bytes = UndoPredictor(ReadSome(decoder, isDamaged), values);
        }
        else if(name == "ASCIIHexDecode" || name == "AHx")
        {
            result.bytes = UnpackHex(result.bytes);
        }
        else if(name == "ASCII85Decode" || name == "A85")
        {
            result.bytes = UnpackBase85(result.bytes);
        }
        else if(name == "RunLengthDecode" || name == "RL")
        {
            result.bytes = UnpackRuns(result.bytes);
        }
        else if(!name.isEmpty() && name != "Crypt")
        {
            result.filter = name;
            result.settings = values;
        }
    }
    return result;
}

QByteArray NPdfFilters::UnpackDeflate(const QByteArray& data)
{
    constexpr qsizetype HEAD_SIZE = 2;
    constexpr int CHECK = 31;
    constexpr quint8 KIND_MASK = 15;
    constexpr quint8 DEFLATE = 8;
    // Some files have a line end in front of the data, or no header at all.
    qsizetype start = 0;
    while(start < data.size() && (data[start] == '\r' || data[start] == '\n'))
    {
        start++;
    }
    const bool hasHead = data.size() >= start + HEAD_SIZE && (data[start] & KIND_MASK) == DEFLATE && (static_cast<quint8>(data[start]) << BYTE_BITS | static_cast<quint8>(data[start + 1])) % CHECK == 0;
    NInflateDecoder decoder(MakeInput(std::make_unique<NMemorySource>(data.mid(hasHead ? start + HEAD_SIZE : 0))));
    bool isDamaged = false;
    QByteArray plain = ReadSome(decoder, isDamaged);
    if(isDamaged)
    {
        plain = NSlowInflate(data.mid(hasHead ? start + HEAD_SIZE : 0)).Run();
    }
    return plain;
}

QByteArray NPdfFilters::UnpackLzw(const QByteArray& data, const bool isEarly)
{
    constexpr quint32 CLEAR_CODE = 256;
    constexpr quint32 END_CODE = 257;
    constexpr unsigned MIN_BITS = 9;
    constexpr unsigned MAX_BITS = 12;
    struct NString
    {
        qsizetype pos = 0; // in the unpacked data
        qsizetype size = 0;
    };
    std::vector<NString> strings; // for the codes after END_CODE
    QByteArray plain;
    quint32 bits = 0;
    unsigned bitCount = 0;
    unsigned codeBits = MIN_BITS;
    NString previous;
    for(const char byte : data)
    {
        bits = bits << BYTE_BITS | static_cast<quint8>(byte);
        bitCount += BYTE_BITS;
        if(bitCount < codeBits)
        {
            continue;
        }
        bitCount -= codeBits;
        const quint32 code = bits >> bitCount & ((1U << codeBits) - 1);
        if(code == CLEAR_CODE)
        {
            strings.clear();
            codeBits = MIN_BITS;
            previous = {};
            continue;
        }
        const size_t index = code > END_CODE ? code - END_CODE - 1 : 0;
        const bool isNext = index == strings.size() && previous.size > 0;
        if(code == END_CODE || (code > END_CODE && index >= strings.size() && !isNext))
        {
            break;
        }
        const qsizetype start = plain.size();
        if(code < CLEAR_CODE)
        {
            plain += static_cast<char>(code);
        }
        else
        {
            // A new string is the previous one with the letter that comes after it.
            const NString string = isNext ? NString{ previous.pos, previous.size + 1 } : strings[index];
            plain.resize(start + string.size);
            for(qsizetype place = 0; place < string.size; place++)
            {
                plain[start + place] = plain[string.pos + place];
            }
        }
        if(previous.size > 0 && strings.size() + END_CODE + 1 < (size_t{ 1 } << MAX_BITS))
        {
            strings.push_back({ previous.pos, previous.size + 1 });
        }
        previous = { start, plain.size() - start };
        const size_t nextCode = strings.size() + END_CODE + 1 + (isEarly ? 1 : 0);
        codeBits = std::clamp(static_cast<unsigned>(std::bit_width(nextCode)), MIN_BITS, MAX_BITS);
        CheckSize(plain.size());
    }
    return plain;
}

QByteArray NPdfFilters::UnpackHex(const QByteArray& data)
{
    const NPdfValue text = NPdfParser('<' + data + '>').Read();
    return text.GetBytes();
}

QByteArray NPdfFilters::UnpackBase85(const QByteArray& data)
{
    constexpr int GROUP_SIZE = 5;
    constexpr quint32 BASE = 85;
    QByteArray plain;
    quint32 number = 0;
    int count = 0;
    const auto addBytes = [&plain, &number](int size)
    {
        for(int byte = 0; byte < size; byte++)
        {
            plain += static_cast<char>(number >> (3 - byte) * static_cast<int>(BYTE_BITS));
        }
        number = 0;
    };
    for(qsizetype index = data.startsWith("<~") ? 2 : 0; index < data.size() && data[index] != '~'; index++)
    {
        const char letter = data[index];
        if(letter == 'z' && count == 0)
        {
            addBytes(GROUP_SIZE - 1);
        }
        else if(letter >= '!' && letter <= 'u')
        {
            number = number * BASE + static_cast<quint32>(letter - '!');
            count++;
            if(count == GROUP_SIZE)
            {
                addBytes(GROUP_SIZE - 1);
                count = 0;
            }
        }
    }
    if(count > 1)
    {
        for(int missing = count; missing < GROUP_SIZE; missing++)
        {
            number = number * BASE + BASE - 1;
        }
        addBytes(count - 1);
    }
    return plain;
}

QByteArray NPdfFilters::UnpackRuns(const QByteArray& data)
{
    constexpr int END_MARK = 128;
    constexpr int LONGEST = 257;
    QByteArray plain;
    for(qsizetype pos = 0; pos < data.size();)
    {
        const int mark = static_cast<quint8>(data[pos]);
        pos++;
        if(mark == END_MARK)
        {
            break;
        }
        if(mark < END_MARK)
        {
            plain += data.mid(pos, mark + 1);
            pos += mark + 1;
        }
        else if(pos < data.size())
        {
            plain.append(LONGEST - mark, data[pos]);
            pos++;
        }
        CheckSize(plain.size());
    }
    return plain;
}

QByteArray NPdfFilters::UndoPredictor(const QByteArray& data, const NPdfValue& settings)
{
    constexpr qint64 DIFFERENCES = 2; // of the pixels
    constexpr qint64 FIRST_OF_PNG = 10;
    constexpr qint64 MAX_COLORS = 64;
    constexpr qint64 MAX_COLUMNS = 1 << 28;
    constexpr qint64 WIDE_BITS = 16;
    const qint64 kind = settings.Get("Predictor").GetInteger(1);
    if(kind != DIFFERENCES && kind < FIRST_OF_PNG)
    {
        return data;
    }
    const qint64 colors = settings.Get("Colors").GetInteger(1);
    const qint64 bits = settings.Get("BitsPerComponent").GetInteger(BYTE_BITS);
    const qint64 columns = settings.Get("Columns").GetInteger(1);
    if(colors < 1 || colors > MAX_COLORS || bits < 1 || bits > WIDE_BITS || columns < 1 || columns > MAX_COLUMNS)
    {
        ThrowDamaged();
    }
    const qsizetype rowSize = (columns * colors * bits + BYTE_BITS - 1) / BYTE_BITS;
    const qsizetype step = std::max<qsizetype>(1, colors * bits / BYTE_BITS);
    QByteArray plain;
    if(kind == DIFFERENCES)
    {
        plain = data;
        for(qsizetype row = 0; row < plain.size(); row += rowSize)
        {
            const qsizetype end = std::min(row + rowSize, plain.size());
            if(bits == BYTE_BITS)
            {
                for(qsizetype pos = row + step; pos < end; pos++)
                {
                    plain[pos] = static_cast<char>(plain[pos] + plain[pos - step]);
                }
            }
            else if(bits == WIDE_BITS)
            {
                for(qsizetype pos = row + step; pos + 1 < end; pos += 2)
                {
                    const quint16 sum = static_cast<quint16>(qFromBigEndian<quint16>(plain.constData() + pos) + qFromBigEndian<quint16>(plain.constData() + pos - step));
                    qToBigEndian(sum, plain.data() + pos);
                }
            }
            else
            {
                std::vector<int> last(static_cast<size_t>(colors));
                const int mask = (1 << bits) - 1;
                for(qsizetype value = 0; value < columns * colors && row + value * bits / BYTE_BITS < end; value++)
                {
                    const qsizetype pos = row + value * bits / BYTE_BITS;
                    const int shift = static_cast<int>(BYTE_BITS - bits - value * bits % BYTE_BITS);
                    const int old = static_cast<quint8>(plain[pos]);
                    int& sum = last[static_cast<size_t>(value % colors)];
                    sum = (sum + (old >> shift)) & mask;
                    plain[pos] = static_cast<char>((old & ~(mask << shift)) | sum << shift);
                }
            }
        }
        return plain;
    }
    // Each row starts with its filter.
    const qsizetype rows = (data.size() + rowSize) / (rowSize + 1);
    plain.resize(rows * rowSize);
    plain.fill('\0');
    for(qsizetype row = 0; row < rows; row++)
    {
        const qsizetype from = row * (rowSize + 1);
        const quint8 filter = static_cast<quint8>(data[from]);
        const qsizetype count = std::min(rowSize, data.size() - from - 1);
        const char* const in = data.constData() + from + 1;
        char* const out = plain.data() + row * rowSize;
        for(qsizetype pos = 0; pos < count; pos++)
        {
            const int left = pos >= step ? static_cast<quint8>(out[pos - step]) : 0;
            const int up = row > 0 ? static_cast<quint8>(out[pos - rowSize]) : 0;
            const int corner = row > 0 && pos >= step ? static_cast<quint8>(out[pos - step - rowSize]) : 0;
            out[pos] = static_cast<char>(in[pos] + Guess(filter, left, up, corner));
        }
    }
    return plain;
}

}
