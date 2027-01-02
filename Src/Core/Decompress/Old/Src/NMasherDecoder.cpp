#include "NMasherDecoder.h"

#include "NArchiveError.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 BYTE_VALUES = 256;
constexpr size_t MIN_MATCH = 3;
// Each window starts one longest match before its end, and moves on by this much after every track.
constexpr size_t QUICK_STEP = 5;
constexpr size_t MEDIUM_STEP = 66;
constexpr size_t DEEP_STEP = 60;
constexpr size_t QUICK_WINDOW = 256;

enum class NMasherMethod : quint8
{
    STORE,
    RUNS,
    QUICK,
    MEDIUM,
    DEEP,
    HEAVY_SMALL,
    HEAVY_LARGE
};

}

template <size_t SYMBOLS, unsigned BITS>
void NMasherDecoder::NCode<SYMBOLS, BITS>::Read(NMsbBitReader& bits, const unsigned countBits, const unsigned lengthBits)
{
    const size_t count = bits.Read(countBits);
    this->single = std::nullopt;
    if(count == 0)
    {
        this->single = bits.Read(countBits);
        return;
    }
    if(count > SYMBOLS)
    {
        ThrowDamaged();
    }
    std::array<quint8, SYMBOLS> lengths{};
    for(quint8& length : std::span(lengths).first(count))
    {
        length = static_cast<quint8>(bits.Read(lengthBits));
    }
    this->table.Build(lengths.data(), lengths.size());
}

template <size_t SYMBOLS, unsigned BITS>
quint32 NMasherDecoder::NCode<SYMBOLS, BITS>::Decode(NMsbBitReader& bits) const
{
    bits.Fill();
    const quint32 symbol = this->single ? *this->single : this->table.Decode(bits);
    return symbol;
}

NMasherDecoder::NMasherDecoder()
    : window(WINDOW_SIZE)
{
    NLzhufTree::BuildOffsets(this->offsetTable);
    Reset();
}

void NMasherDecoder::Reset()
{
    std::ranges::fill(this->window, quint8{ 0 });
    this->quickPos = QUICK_WINDOW - QUICK_STEP;
    this->mediumPos = WINDOW_SIZE - MEDIUM_STEP;
    this->deepPos = WINDOW_SIZE - DEEP_STEP;
    this->heavyPos = 0;
    this->lastDistance = 1;
    this->tree.reset();
}

std::vector<quint8> NMasherDecoder::Unpack(const NTrack& track, const QByteArray& packed)
{
    constexpr quint8 KEEPS_STATE = 1;
    constexpr quint8 HAS_CODES = 2;
    constexpr quint8 HAS_RUNS = 4; // only asked for the best methods
    constexpr size_t SMALL_WINDOW = 4096;
    constexpr size_t LARGE_WINDOW = 8192;
    const NMasherMethod method = static_cast<NMasherMethod>(track.method);
    const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    if(method == NMasherMethod::STORE || method == NMasherMethod::RUNS)
    {
        if(method == NMasherMethod::STORE && bytes.size() < track.size)
        {
            ThrowDamaged();
        }
        std::vector<quint8> plain = method == NMasherMethod::RUNS ? UnpackRuns(bytes, track.size) : std::vector<quint8>(bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>(track.size));
        return plain;
    }

    // The program read zeros after the end.
    constexpr qsizetype PADDING = 16;
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packed + QByteArray(PADDING, '\0')));
    NMsbBitReader bits(*input);
    this->out.clear();
    this->outSize = track.middleSize;
    bool hasRuns = true;
    switch(method)
    {
    case NMasherMethod::QUICK:
        this->windowMask = QUICK_WINDOW - 1;
        this->windowPos = &this->quickPos;
        UnpackQuick(bits);
        this->quickPos += QUICK_STEP;
        break;
    case NMasherMethod::MEDIUM:
        this->windowMask = WINDOW_SIZE - 1;
        this->windowPos = &this->mediumPos;
        UnpackMedium(bits);
        this->mediumPos += MEDIUM_STEP;
        break;
    case NMasherMethod::DEEP:
        this->windowMask = WINDOW_SIZE - 1;
        this->windowPos = &this->deepPos;
        UnpackDeep(bits);
        this->deepPos += DEEP_STEP;
        break;
    case NMasherMethod::HEAVY_SMALL:
    case NMasherMethod::HEAVY_LARGE:
    {
        const bool hasLargeWindow = method == NMasherMethod::HEAVY_LARGE;
        this->windowMask = (hasLargeWindow ? LARGE_WINDOW : SMALL_WINDOW) - 1;
        this->windowPos = &this->heavyPos;
        UnpackHeavy(bits, hasLargeWindow, (track.flags & HAS_CODES) != 0);
        hasRuns = (track.flags & HAS_RUNS) != 0;
        break;
    }
    default:
        ThrowUnsupported(QStringLiteral("DMS %1").arg(track.method));
    }
    if((track.flags & KEEPS_STATE) == 0)
    {
        Reset();
    }
    std::vector<quint8> plain = hasRuns ? UnpackRuns(this->out, track.size) : std::move(this->out);
    if(plain.size() < track.size)
    {
        ThrowDamaged();
    }
    plain.resize(track.size);
    return plain;
}

void NMasherDecoder::AddByte(const quint8 byte)
{
    this->window[*this->windowPos & this->windowMask] = byte;
    (*this->windowPos)++;
    this->out.push_back(byte);
}

void NMasherDecoder::AddMatch(const size_t distance, const size_t length)
{
    if(length > this->outSize - this->out.size())
    {
        ThrowDamaged();
    }
    for(size_t index = 0; index < length; index++)
    {
        AddByte(this->window[(*this->windowPos - distance) & this->windowMask]);
    }
}

void NMasherDecoder::UnpackQuick(NMsbBitReader& bits)
{
    constexpr size_t MIN_QUICK_MATCH = 2;
    while(this->out.size() < this->outSize)
    {
        bits.Fill();
        if(bits.Take(1) != 0)
        {
            AddByte(static_cast<quint8>(bits.Take(8)));
        }
        else
        {
            const size_t length = bits.Take(2) + MIN_QUICK_MATCH;
            AddMatch(bits.Take(8) + 1, length);
        }
        bits.CheckEnd();
    }
}

void NMasherDecoder::UnpackMedium(NMsbBitReader& bits)
{
    while(this->out.size() < this->outSize)
    {
        bits.Fill();
        if(bits.Take(1) != 0)
        {
            AddByte(static_cast<quint8>(bits.Take(8)));
        }
        else
        {
            const size_t length = this->offsetTable.Decode(bits) + MIN_MATCH;
            AddMatch(ReadDistance(bits), length);
        }
        bits.CheckEnd();
    }
}

void NMasherDecoder::UnpackDeep(NMsbBitReader& bits)
{
    if(!this->tree)
    {
        this->tree.emplace();
    }
    while(this->out.size() < this->outSize)
    {
        const quint32 symbol = this->tree->DecodeSymbol(bits);
        if(symbol < BYTE_VALUES)
        {
            AddByte(static_cast<quint8>(symbol));
        }
        else
        {
            AddMatch(ReadDistance(bits), symbol - BYTE_VALUES + MIN_MATCH);
        }
        bits.CheckEnd();
    }
}

void NMasherDecoder::UnpackHeavy(NMsbBitReader& bits, const bool hasLargeWindow, const bool hasCodes)
{
    constexpr unsigned CODE_COUNT_BITS = 9;
    constexpr unsigned CODE_LENGTH_BITS = 5;
    constexpr unsigned DISTANCE_COUNT_BITS = 5;
    constexpr unsigned DISTANCE_LENGTH_BITS = 4;
    const quint32 repeatSymbol = hasLargeWindow ? 14 : 13; // the last distance again
    if(hasCodes)
    {
        this->mainCode.Read(bits, CODE_COUNT_BITS, CODE_LENGTH_BITS);
        this->distanceCode.Read(bits, DISTANCE_COUNT_BITS, DISTANCE_LENGTH_BITS);
    }
    while(this->out.size() < this->outSize)
    {
        const quint32 symbol = this->mainCode.Decode(bits);
        if(symbol < BYTE_VALUES)
        {
            AddByte(static_cast<quint8>(symbol));
            bits.CheckEnd();
            continue;
        }
        const quint32 distanceBits = this->distanceCode.Decode(bits);
        if(distanceBits > repeatSymbol)
        {
            ThrowDamaged();
        }
        if(distanceBits != repeatSymbol)
        {
            const quint32 value = distanceBits == 0 ? 0 : 1U << (distanceBits - 1) | bits.Read(distanceBits - 1);
            this->lastDistance = value + 1;
        }
        AddMatch(this->lastDistance, symbol - BYTE_VALUES + MIN_MATCH);
        bits.CheckEnd();
    }
}

size_t NMasherDecoder::ReadDistance(NMsbBitReader& bits) const
{
    constexpr unsigned LOW_BITS = 8;
    bits.Fill();
    const size_t high = this->offsetTable.Decode(bits);
    return (high << LOW_BITS | bits.Take(LOW_BITS)) + 1;
}

std::vector<quint8> NMasherDecoder::UnpackRuns(const std::span<const quint8> packed, const size_t size)
{
    constexpr quint8 MARK = 0x90;
    constexpr quint8 IS_LONG = 0xFF;
    std::vector<quint8> plain;
    plain.reserve(size);
    size_t pos = 0;
    const auto next = [&packed, &pos]
    {
        if(pos >= packed.size())
        {
            ThrowDamaged();
        }
        const quint8 byte = packed[pos];
        pos++;
        return byte;
    };
    while(plain.size() < size)
    {
        const quint8 byte = next();
        const quint8 run = byte == MARK ? next() : 1;
        if(byte != MARK || run == 0)
        {
            plain.push_back(byte);
            continue;
        }
        const quint8 value = next();
        size_t count = run;
        if(run == IS_LONG)
        {
            count = size_t{ next() } << 8;
            count |= next();
        }
        if(count > size - plain.size())
        {
            ThrowDamaged();
        }
        plain.insert(plain.end(), count, value);
    }
    return plain;
}

}
