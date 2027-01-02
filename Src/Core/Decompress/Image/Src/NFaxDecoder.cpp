#include "NFaxDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr unsigned MAX_CODE_BITS = 13;
constexpr size_t SHORT_CODES = 64; // then the codes stand for multiples of this
constexpr quint32 FIRST_LONG = 1792;
constexpr quint32 ROW_END = 1; // after 11 zeros
constexpr unsigned ROW_END_BITS = 12;
constexpr quint64 MAX_SIZE = 512ULL * 1024 * 1024;

struct NCode
{
    quint16 code;
    quint8 size;
};

constexpr std::array<NCode, 91> WHITE_CODES{ { { 0x35, 8 }, { 0x7, 6 }, { 0x7, 4 }, { 0x8, 4 }, { 0xB, 4 }, { 0xC, 4 }, { 0xE, 4 }, { 0xF, 4 }, { 0x13, 5 }, { 0x14, 5 }, { 0x7, 5 }, { 0x8, 5 }, { 0x8, 6 }, { 0x3, 6 }, { 0x34, 6 }, { 0x35, 6 }, { 0x2A, 6 }, { 0x2B, 6 }, { 0x27, 7 }, { 0xC, 7 }, { 0x8, 7 }, { 0x17, 7 }, { 0x3, 7 }, { 0x4, 7 }, { 0x28, 7 }, { 0x2B, 7 }, { 0x13, 7 }, { 0x24, 7 }, { 0x18, 7 }, { 0x2, 8 }, { 0x3, 8 }, { 0x1A, 8 }, { 0x1B, 8 }, { 0x12, 8 }, { 0x13, 8 }, { 0x14, 8 }, { 0x15, 8 }, { 0x16, 8 }, { 0x17, 8 }, { 0x28, 8 }, { 0x29, 8 }, { 0x2A, 8 }, { 0x2B, 8 }, { 0x2C, 8 }, { 0x2D, 8 }, { 0x4, 8 }, { 0x5, 8 }, { 0xA, 8 }, { 0xB, 8 }, { 0x52, 8 }, { 0x53, 8 }, { 0x54, 8 }, { 0x55, 8 }, { 0x24, 8 }, { 0x25, 8 }, { 0x58, 8 }, { 0x59, 8 }, { 0x5A, 8 }, { 0x5B, 8 }, { 0x4A, 8 }, { 0x4B, 8 }, { 0x32, 8 }, { 0x33, 8 }, { 0x34, 8 }, { 0x1B, 5 }, { 0x12, 5 }, { 0x17, 6 }, { 0x37, 7 }, { 0x36, 8 }, { 0x37, 8 }, { 0x64, 8 }, { 0x65, 8 }, { 0x68, 8 }, { 0x67, 8 }, { 0xCC, 9 }, { 0xCD, 9 }, { 0xD2, 9 }, { 0xD3, 9 }, { 0xD4, 9 }, { 0xD5, 9 }, { 0xD6, 9 }, { 0xD7, 9 }, { 0xD8, 9 }, { 0xD9, 9 }, { 0xDA, 9 }, { 0xDB, 9 }, { 0x98, 9 }, { 0x99, 9 }, { 0x9A, 9 }, { 0x18, 6 }, { 0x9B, 9 } } };
constexpr std::array<NCode, 91> BLACK_CODES{ { { 0x37, 10 }, { 0x2, 3 }, { 0x3, 2 }, { 0x2, 2 }, { 0x3, 3 }, { 0x3, 4 }, { 0x2, 4 }, { 0x3, 5 }, { 0x5, 6 }, { 0x4, 6 }, { 0x4, 7 }, { 0x5, 7 }, { 0x7, 7 }, { 0x4, 8 }, { 0x7, 8 }, { 0x18, 9 }, { 0x17, 10 }, { 0x18, 10 }, { 0x8, 10 }, { 0x67, 11 }, { 0x68, 11 }, { 0x6C, 11 }, { 0x37, 11 }, { 0x28, 11 }, { 0x17, 11 }, { 0x18, 11 }, { 0xCA, 12 }, { 0xCB, 12 }, { 0xCC, 12 }, { 0xCD, 12 }, { 0x68, 12 }, { 0x69, 12 }, { 0x6A, 12 }, { 0x6B, 12 }, { 0xD2, 12 }, { 0xD3, 12 }, { 0xD4, 12 }, { 0xD5, 12 }, { 0xD6, 12 }, { 0xD7, 12 }, { 0x6C, 12 }, { 0x6D, 12 }, { 0xDA, 12 }, { 0xDB, 12 }, { 0x54, 12 }, { 0x55, 12 }, { 0x56, 12 }, { 0x57, 12 }, { 0x64, 12 }, { 0x65, 12 }, { 0x52, 12 }, { 0x53, 12 }, { 0x24, 12 }, { 0x37, 12 }, { 0x38, 12 }, { 0x27, 12 }, { 0x28, 12 }, { 0x58, 12 }, { 0x59, 12 }, { 0x2B, 12 }, { 0x2C, 12 }, { 0x5A, 12 }, { 0x66, 12 }, { 0x67, 12 }, { 0xF, 10 }, { 0xC8, 12 }, { 0xC9, 12 }, { 0x5B, 12 }, { 0x33, 12 }, { 0x34, 12 }, { 0x35, 12 }, { 0x6C, 13 }, { 0x6D, 13 }, { 0x4A, 13 }, { 0x4B, 13 }, { 0x4C, 13 }, { 0x4D, 13 }, { 0x72, 13 }, { 0x73, 13 }, { 0x74, 13 }, { 0x75, 13 }, { 0x76, 13 }, { 0x77, 13 }, { 0x52, 13 }, { 0x53, 13 }, { 0x54, 13 }, { 0x55, 13 }, { 0x5A, 13 }, { 0x5B, 13 }, { 0x64, 13 }, { 0x65, 13 } } };
constexpr std::array<NCode, 13> LONG_CODES{ { { 0x8, 11 }, { 0xC, 11 }, { 0xD, 11 }, { 0x12, 12 }, { 0x13, 12 }, { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x1C, 12 }, { 0x1D, 12 }, { 0x1E, 12 }, { 0x1F, 12 } } };

struct NLength
{
    quint16 length = 0;
    quint8 size = 0; // 0 for bits that are no code
};
using NLengths = std::array<NLength, size_t{ 1 } << MAX_CODE_BITS>;

[[nodiscard]] NLengths MakeLengths(std::span<const NCode> codes)
{
    NLengths lengths{};
    const auto add = [&lengths](const NCode& code, size_t length)
    {
        const unsigned rest = MAX_CODE_BITS - code.size;
        for(size_t index = 0; index < (size_t{ 1 } << rest); index++)
        {
            lengths[(size_t{ code.code } << rest) + index] = { static_cast<quint16>(length), code.size };
        }
    };
    for(size_t index = 0; index < codes.size(); index++)
    {
        add(codes[index], index < SHORT_CODES ? index : (index - SHORT_CODES + 1) * SHORT_CODES);
    }
    for(size_t index = 0; index < LONG_CODES.size(); index++)
    {
        add(LONG_CODES[index], FIRST_LONG + index * SHORT_CODES);
    }
    return lengths;
}

}

NFaxDecoder::NFaxDecoder(std::span<const quint8> data, const NSettings& settings)
    : data(data)
    , settings(settings)
{
    if(quint64{ settings.width } / BYTE_BITS * std::max<quint64>(settings.height, 1) > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

size_t NFaxDecoder::GetUsed() const
{
    return std::min((this->bitPos + BYTE_BITS - 1) / BYTE_BITS, this->data.size());
}

// The next bits. Past the end they are zero.
quint32 NFaxDecoder::Peek(unsigned size) const
{
    constexpr size_t BYTES = 5;
    const size_t start = this->bitPos / BYTE_BITS;
    quint64 bits = 0;
    for(size_t index = start; index < start + BYTES; index++)
    {
        bits = bits << BYTE_BITS | (index < this->data.size() ? this->data[index] : 0);
    }
    const size_t unused = BYTES * BYTE_BITS - this->bitPos % BYTE_BITS - size;
    return static_cast<quint32>(bits >> unused & ((quint64{ 1 } << size) - 1));
}

// Returns true if there was the mark between two rows. Any number of zeros can come before it.
bool NFaxDecoder::SkipRowEnd()
{
    if(Peek(ROW_END_BITS) > ROW_END)
    {
        return false;
    }
    const size_t start = this->bitPos;
    const size_t end = this->data.size() * BYTE_BITS;
    while(this->bitPos < end && Peek(1) == 0)
    {
        this->bitPos++;
    }
    const bool isMark = this->bitPos < end && this->bitPos - start + 1 >= ROW_END_BITS;
    this->bitPos = isMark ? this->bitPos + 1 : end;
    return isMark;
}

std::vector<quint8> NFaxDecoder::Decode()
{
    constexpr quint32 PAGE_END = 0x001001; // two marks
    constexpr unsigned PAGE_END_BITS = 24;
    constexpr quint32 MAX_HEIGHT = 1 << 20; // if the height is not known
    const size_t rowSize = (this->settings.width + size_t{ BYTE_BITS } - 1) / BYTE_BITS;
    const quint32 height = this->settings.height > 0 ? this->settings.height : MAX_HEIGHT;
    std::vector<quint8> rows;
    const bool isPage = this->settings.kind == NKind::PAGE;
    for(quint32 row = 0; row < height && this->bitPos < this->data.size() * BYTE_BITS; row++)
    {
        if(this->settings.isByteAligned)
        {
            this->bitPos = (this->bitPos + BYTE_BITS - 1) / BYTE_BITS * BYTE_BITS;
        }
        if(isPage && Peek(PAGE_END_BITS) == PAGE_END)
        {
            break;
        }
        int marks = 0;
        bool isAlone = true;
        do
        {
            marks += !isPage && SkipRowEnd() ? 1 : 0;
            if(this->settings.kind == NKind::MIXED)
            {
                isAlone = Peek(1) != 0;
                this->bitPos++;
            }
        } while(!isPage && marks < 2 && Peek(ROW_END_BITS) == ROW_END);
        if(marks >= 2)
        {
            break;
        }
        this->changes.clear();
        const bool isRight = isPage || !isAlone ? ReadChanges() : ReadRow();
        if(rows.size() + rowSize > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        rows.resize(rows.size() + rowSize);
        quint8* const line = rows.data() + rows.size() - rowSize;
        for(size_t index = 0; index < this->changes.size(); index += 2)
        {
            const quint32 end = index + 1 < this->changes.size() ? this->changes[index + 1] : this->settings.width;
            for(quint32 place = this->changes[index]; place < end; place++)
            {
                line[place / BYTE_BITS] |= static_cast<quint8>(1U << (BYTE_BITS - 1 - place % BYTE_BITS));
            }
        }
        if(!isRight && isPage)
        {
            break;
        }
        while(!isRight && this->bitPos < this->data.size() * BYTE_BITS && Peek(ROW_END_BITS) != ROW_END)
        {
            this->bitPos++; // to the next row
        }
        std::swap(this->above, this->changes);
    }
    if(isPage && Peek(PAGE_END_BITS) == PAGE_END)
    {
        this->bitPos += PAGE_END_BITS;
    }
    rows.resize(this->settings.height > 0 ? rowSize * this->settings.height : rows.size());
    return rows;
}

// The color changes at this place. Two changes at the same place are none.
void NFaxDecoder::AddChange(quint32 place)
{
    if(!this->changes.empty() && this->changes.back() == place)
    {
        this->changes.pop_back();
    }
    else
    {
        this->changes.push_back(place);
    }
}

bool NFaxDecoder::ReadRow()
{
    quint32 place = 0;
    bool isBlack = false;
    while(place < this->settings.width)
    {
        const std::optional<quint32> length = ReadLength(isBlack);
        if(!length || *length > this->settings.width - place)
        {
            return false;
        }
        place += *length;
        isBlack = !isBlack;
        AddChange(place);
    }
    return true;
}

bool NFaxDecoder::ReadChanges()
{
    const qint64 width = this->settings.width;
    qint64 place = -1;
    bool isBlack = false;
    size_t next = 0; // in the row above
    while(place < width)
    {
        // The next change above to the other color
        while(next > 0 && this->above[next - 1] > place)
        {
            next--;
        }
        while(next < this->above.size() && (this->above[next] <= place || next % 2 != (isBlack ? 1 : 0)))
        {
            next++;
        }
        const qint64 first = next < this->above.size() ? this->above[next] : width;
        const qint64 second = next + 1 < this->above.size() ? this->above[next + 1] : width;
        int shift = 0;
        const NMode mode = ReadMode(shift);
        if(mode == NMode::PASS)
        {
            place = second;
        }
        else if(mode == NMode::LENGTHS)
        {
            const std::optional<quint32> length = ReadLength(isBlack);
            const std::optional<quint32> otherLength = ReadLength(!isBlack);
            place = std::max<qint64>(place, 0);
            if(!length || !otherLength || place + *length + *otherLength > width)
            {
                return false;
            }
            AddChange(static_cast<quint32>(place + *length));
            place += *length + *otherLength;
            AddChange(static_cast<quint32>(place));
        }
        else if(mode == NMode::VERTICAL)
        {
            const qint64 change = first + shift;
            if(change < std::max<qint64>(place, 0) || change > width)
            {
                return false;
            }
            place = change;
            isBlack = !isBlack;
            AddChange(static_cast<quint32>(place));
            next = std::min(next + 1, this->above.size());
        }
        else
        {
            return false;
        }
    }
    return true;
}

NFaxDecoder::NMode NFaxDecoder::ReadMode(int& shift)
{
    struct NModeCode
    {
        quint8 code;
        quint8 size;
        NMode mode;
        int shift;
    };
    static constexpr std::array<NModeCode, 9> MODES{ { { 1, 1, NMode::VERTICAL, 0 }, { 3, 3, NMode::VERTICAL, 1 }, { 2, 3, NMode::VERTICAL, -1 }, { 1, 3, NMode::LENGTHS, 0 }, { 1, 4, NMode::PASS, 0 }, { 3, 6, NMode::VERTICAL, 2 }, { 2, 6, NMode::VERTICAL, -2 }, { 3, 7, NMode::VERTICAL, 3 }, { 2, 7, NMode::VERTICAL, -3 } } };
    NMode mode = NMode::END;
    for(const NModeCode& code : MODES)
    {
        if(Peek(code.size) == code.code)
        {
            this->bitPos += code.size;
            mode = code.mode;
            shift = code.shift;
            break;
        }
    }
    return mode;
}

// Long lengths have several codes, and the last one is below 64.
std::optional<quint32> NFaxDecoder::ReadLength(bool isBlack)
{
    static const NLengths WHITE_LENGTHS = MakeLengths(WHITE_CODES);
    static const NLengths BLACK_LENGTHS = MakeLengths(BLACK_CODES);
    quint32 length = 0;
    while(true)
    {
        const NLength& code = (isBlack ? BLACK_LENGTHS : WHITE_LENGTHS)[Peek(MAX_CODE_BITS)];
        if(code.size == 0 || length > this->settings.width)
        {
            return std::nullopt;
        }
        this->bitPos += code.size;
        length += code.length;
        if(code.length < SHORT_CODES)
        {
            return length;
        }
    }
}

}
