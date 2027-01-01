#include "NMeshoptBlock.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t GROUP_SIZE = 16;
constexpr size_t CHANNEL_SIZE = 4;

class NByteReader final
{
public:
    explicit NByteReader(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] quint8 Read()
    {
        if(this->pos == this->data.size())
        {
            ThrowDamaged();
        }
        return this->data[this->pos++];
    }

    [[nodiscard]] quint32 ReadNumber()
    {
        constexpr int MAX_BYTES = 5;
        constexpr int BITS = 7;
        constexpr quint8 MORE = 0x80;
        quint32 number = 0;
        for(int index = 0; index < MAX_BYTES; index++)
        {
            const quint8 value = Read();
            number |= static_cast<quint32>(value & (MORE - 1)) << (index * BITS);
            if(value < MORE)
            {
                break;
            }
        }
        return number;
    }

private:
    std::span<const quint8> data;
    size_t pos = 0;
};

template <typename TNumber>
[[nodiscard]] TNumber Unfold(TNumber value)
{
    return static_cast<TNumber>((value & 1) != 0 ? ~(value >> 1) : value >> 1);
}

// The differences of 16 numbers. width: how many bits each one has
void ReadGroup(NByteReader& input, int width, std::array<quint8, GROUP_SIZE>& out)
{
    constexpr int BITS = 8;
    if(width == 0)
    {
        out.fill(0);
        return;
    }
    if(width == BITS)
    {
        for(quint8& value : out)
        {
            value = input.Read();
        }
        return;
    }
    const quint8 large = static_cast<quint8>((1 << width) - 1); // the number follows as a byte
    quint8 bits = 0;
    int left = 0;
    for(quint8& value : out)
    {
        if(left == 0)
        {
            bits = input.Read();
            left = BITS;
        }
        left -= width;
        // Single bits begin at the lowest one, and all others at the highest one.
        value = (bits >> (width == 1 ? BITS - 1 - left : left)) & large;
    }
    for(quint8& value : out)
    {
        if(value == large)
        {
            value = input.Read();
        }
    }
}

// Adds the differences to the value before. mode: what the four bytes of a channel are
void AddDifference(quint8 mode, quint8* last, quint8* value)
{
    constexpr quint8 KIND_MASK = 0xF;
    constexpr int TURN_SHIFT = 4;
    constexpr quint8 BYTES = 0;
    constexpr quint8 WORDS = 1;
    if(mode == BYTES)
    {
        for(size_t byte = 0; byte < CHANNEL_SIZE; byte++)
        {
            value[byte] = static_cast<quint8>(last[byte] + Unfold(value[byte]));
        }
    }
    else if(mode == WORDS)
    {
        for(size_t byte = 0; byte < CHANNEL_SIZE; byte += sizeof(quint16))
        {
            const quint16 difference = Unfold(qFromLittleEndian<quint16>(value + byte));
            qToLittleEndian(static_cast<quint16>(qFromLittleEndian<quint16>(last + byte) + difference), value + byte);
        }
    }
    else if((mode & KIND_MASK) == 2)
    {
        const quint32 difference = std::rotl(qFromLittleEndian<quint32>(value), mode >> TURN_SHIFT);
        qToLittleEndian(qFromLittleEndian<quint32>(last) ^ difference, value);
    }
    else
    {
        ThrowDamaged();
    }
    std::memcpy(last, value, CHANNEL_SIZE);
}

// The last things that were used, where 0 is the newest one
template <typename TItem>
class NRecent final
{
public:
    void Push(const TItem& item)
    {
        this->items[this->next % this->items.size()] = item;
        this->next++;
    }

    [[nodiscard]] const TItem& Get(size_t age) const
    {
        return this->items[(this->next - 1 - age) % this->items.size()];
    }

private:
    std::array<TItem, 16> items{};
    size_t next = 16;
};

class NTriangleDecoder final
{
public:
    NTriangleDecoder(std::span<const quint8> codes, std::span<const quint8> extra, std::span<const quint8> table)
        : codes(codes)
        , extra(extra)
        , table(table)
    {
    }

    [[nodiscard]] std::vector<quint32> Decode()
    {
        this->indices.reserve(this->codes.size() * 3);
        for(const quint8 code : this->codes)
        {
            if(code < 0xF0)
            {
                DecodeNeighbor(code >> 4, code & 0xF);
            }
            else
            {
                DecodeAlone(code & 0xF);
            }
        }
        return std::move(this->indices);
    }

private:
    using NEdge = std::array<quint32, 2>;

    [[nodiscard]] quint32 ReadIndex()
    {
        this->last += Unfold(this->extra.ReadNumber());
        return this->last;
    }

    // A triangle that shares an edge with a recent one
    void DecodeNeighbor(size_t edgeAge, quint8 kind)
    {
        constexpr quint8 BEFORE_LAST = 0xD;
        constexpr quint8 EXPLICIT = 0xF;
        const NEdge edge = this->edges.Get(edgeAge);
        quint32 corner = 0;
        if(kind == 0)
        {
            corner = this->next++;
        }
        else if(kind < BEFORE_LAST)
        {
            corner = this->corners.Get(kind);
        }
        else if(kind < EXPLICIT)
        {
            this->last += kind == BEFORE_LAST ? 0xFFFFFFFF : 1;
            corner = this->last;
        }
        else
        {
            corner = ReadIndex();
        }
        if(kind == 0 || kind >= BEFORE_LAST)
        {
            this->corners.Push(corner);
        }
        this->indices.insert(this->indices.end(), { edge[0], edge[1], corner });
        this->edges.Push({ corner, edge[1] });
        this->edges.Push({ edge[0], corner });
    }

    void DecodeAlone(quint8 kind)
    {
        constexpr quint8 FIRST_EXPLICIT = 0xE;
        const bool isExplicit = kind >= FIRST_EXPLICIT;
        const quint8 pair = isExplicit ? this->extra.Read() : this->table[kind];
        if(isExplicit && pair == 0)
        {
            this->next = 0;
        }
        const quint32 first = kind == 0xF ? ReadIndex() : this->next++;
        const auto [second, isSecondNew] = ReadCorner(pair >> 4, isExplicit);
        const auto [third, isThirdNew] = ReadCorner(pair & 0xF, isExplicit);
        this->indices.insert(this->indices.end(), { first, second, third });
        this->edges.Push({ second, first });
        this->edges.Push({ third, second });
        this->edges.Push({ first, third });
        this->corners.Push(first);
        if(isSecondNew)
        {
            this->corners.Push(second);
        }
        if(isThirdNew)
        {
            this->corners.Push(third);
        }
    }

    // Returns the corner, and whether it was not used recently.
    [[nodiscard]] std::pair<quint32, bool> ReadCorner(quint8 kind, bool isExplicit)
    {
        std::pair<quint32, bool> corner{ 0, true };
        if(kind == 0)
        {
            corner.first = this->next++;
        }
        else if(kind == 0xF && isExplicit)
        {
            corner.first = ReadIndex();
        }
        else
        {
            corner = { this->corners.Get(static_cast<size_t>(kind) - 1), false };
        }
        return corner;
    }

    std::span<const quint8> codes;
    NByteReader extra;
    std::span<const quint8> table;
    std::vector<quint32> indices;
    NRecent<NEdge> edges;
    NRecent<quint32> corners;
    quint32 next = 0;
    quint32 last = 0;
};

template <typename TNumber>
void UnpackDirections(std::span<quint8> vertices)
{
    static constexpr float MAX = std::numeric_limits<TNumber>::max();
    constexpr size_t COMPONENTS = 4;
    std::array<TNumber, COMPONENTS> stored{};
    for(size_t offset = 0; offset + sizeof(stored) <= vertices.size(); offset += sizeof(stored))
    {
        // shortcut: the numbers are in the order of this processor, which is the same on all systems this app runs on.
        std::memcpy(stored.data(), vertices.data() + offset, sizeof(stored));
        const float one = stored[2] == 0 ? 1.0F : static_cast<float>(stored[2]);
        float x = static_cast<float>(stored[0]) / one;
        float y = static_cast<float>(stored[1]) / one;
        const float z = 1.0F - std::abs(x) - std::abs(y);
        const float fold = std::min(z, 0.0F);
        x -= std::copysign(fold, x);
        y -= std::copysign(fold, y);
        const float length = std::max(std::sqrt(x * x + y * y + z * z), std::numeric_limits<float>::min());
        const auto round = [length](float value)
        {
            return static_cast<TNumber>(std::lround(std::clamp(value / length, -1.0F, 1.0F) * MAX));
        };
        stored = { round(x), round(y), round(z), stored[3] };
        std::memcpy(vertices.data() + offset, stored.data(), sizeof(stored));
    }
}

template <typename TNumber>
void UnpackColors(std::span<quint8> vertices)
{
    static constexpr float MAX = std::numeric_limits<TNumber>::max();
    using TSigned = std::make_signed_t<TNumber>;
    std::array<TNumber, 4> stored{};
    for(size_t offset = 0; offset + sizeof(stored) <= vertices.size(); offset += sizeof(stored))
    {
        std::memcpy(stored.data(), vertices.data() + offset, sizeof(stored));
        const int range = (1 << std::bit_width(stored[3])) - 1;
        const int light = stored[0];
        const int orange = static_cast<TSigned>(stored[1]);
        const int green = static_cast<TSigned>(stored[2]);
        const int alpha = stored[3] & (range >> 1);
        const auto scale = [range](int value)
        {
            return static_cast<TNumber>(std::lround(std::clamp(static_cast<float>(value) * MAX / static_cast<float>(std::max(range, 1)), 0.0F, MAX)));
        };
        stored = { scale(light + orange - green), scale(light + green), scale(light - orange - green), scale(alpha << 1 | (alpha & 1)) };
        std::memcpy(vertices.data() + offset, stored.data(), sizeof(stored));
    }
}

}

std::vector<quint8> NMeshoptBlock::DecodeVertices(std::span<const quint8> packed, size_t count, size_t stride)
{
    constexpr quint8 FIRST_VERSION = 0xA0;
    constexpr quint8 SECOND_VERSION = 0xA1;
    constexpr size_t MAX_STRIDE = 256;
    constexpr size_t BLOCK_BYTES = 8192;
    constexpr size_t MAX_BLOCK = 256;
    constexpr size_t MODES_IN_BYTE = 4;
    if(stride == 0 || stride > MAX_STRIDE || stride % CHANNEL_SIZE != 0 || packed.empty() || (packed[0] != FIRST_VERSION && packed[0] != SECOND_VERSION))
    {
        ThrowDamaged();
    }
    const bool isSecond = packed[0] == SECOND_VERSION;
    const size_t channelCount = stride / CHANNEL_SIZE;
    const size_t tailSize = isSecond ? std::max<size_t>(stride + channelCount, 24) : std::max<size_t>(stride, 32);
    if(packed.size() < tailSize + 1)
    {
        ThrowDamaged();
    }
    const std::span<const quint8> tail = packed.last(isSecond ? stride + channelCount : stride);
    std::vector<quint8> last(tail.begin(), tail.begin() + static_cast<std::ptrdiff_t>(stride));
    std::vector<quint8> channels(tail.begin() + static_cast<std::ptrdiff_t>(stride), tail.end());
    channels.resize(channelCount, 0);

    // The bits of the numbers in a group, by the control mode and by the mode of the group
    constexpr size_t SKIP = 3;
    constexpr size_t STORED = 4;
    constexpr size_t OLD = 2;
    static constexpr std::array<std::array<int, 4>, 3> WIDTHS{ { { 0, 1, 2, 4 }, { 1, 2, 4, 8 }, { 0, 2, 4, 8 } } };
    NByteReader input(packed.subspan(1, packed.size() - 1 - tailSize));
    std::vector<quint8> vertices(count * stride);
    const size_t maxBlock = std::min(BLOCK_BYTES / stride / GROUP_SIZE * GROUP_SIZE, MAX_BLOCK);
    std::array<quint8, MAX_BLOCK / GROUP_SIZE / MODES_IN_BYTE> modes{};
    std::array<quint8, MAX_STRIDE / MODES_IN_BYTE> controls{};
    std::array<quint8, GROUP_SIZE> group{};
    for(size_t start = 0; start < count; start += maxBlock)
    {
        const size_t blockSize = std::min(maxBlock, count - start);
        const size_t groupCount = (blockSize + GROUP_SIZE - 1) / GROUP_SIZE;
        for(size_t channel = 0; isSecond && channel < channelCount; channel++)
        {
            controls[channel] = input.Read();
        }
        for(size_t byte = 0; byte < stride; byte++)
        {
            const size_t control = controls[byte / MODES_IN_BYTE] >> (byte % MODES_IN_BYTE * 2) & 3;
            const size_t kind = isSecond ? control + (control >= OLD ? 1 : 0) : OLD;
            if(kind == SKIP)
            {
                continue; // no differences
            }
            for(size_t index = 0; kind != STORED && index < (groupCount + MODES_IN_BYTE - 1) / MODES_IN_BYTE; index++)
            {
                modes[index] = input.Read();
            }
            quint8* out = vertices.data() + start * stride + byte;
            for(size_t index = 0; index < groupCount; index++)
            {
                const size_t mode = modes[index / MODES_IN_BYTE] >> (index % MODES_IN_BYTE * 2) & 3;
                ReadGroup(input, kind == STORED ? 8 : WIDTHS[kind][mode], group);
                const size_t used = std::min(GROUP_SIZE, blockSize - index * GROUP_SIZE);
                for(size_t item = 0; item < used; item++)
                {
                    *out = group[item];
                    out += stride;
                }
            }
        }
    }
    for(size_t offset = 0; offset < vertices.size(); offset += CHANNEL_SIZE)
    {
        const size_t channel = offset % stride / CHANNEL_SIZE;
        AddDifference(channels[channel], last.data() + channel * CHANNEL_SIZE, vertices.data() + offset);
    }
    return vertices;
}

std::vector<quint32> NMeshoptBlock::DecodeTriangles(std::span<const quint8> packed, size_t indexCount)
{
    constexpr quint8 HEADER = 0xE1;
    constexpr size_t TABLE_SIZE = 16;
    const size_t count = indexCount / 3;
    if(packed.size() < 1 + count + TABLE_SIZE || packed[0] != HEADER || indexCount % 3 != 0)
    {
        ThrowDamaged();
    }
    NTriangleDecoder decoder(packed.subspan(1, count), packed.subspan(1 + count, packed.size() - 1 - count - TABLE_SIZE), packed.last(TABLE_SIZE));
    std::vector<quint32> indices = decoder.Decode();
    return indices;
}

std::vector<quint32> NMeshoptBlock::DecodeIndices(std::span<const quint8> packed, size_t indexCount)
{
    constexpr quint8 HEADER = 0xD1;
    constexpr size_t TAIL_SIZE = 4;
    if(packed.size() < 1 + indexCount + TAIL_SIZE || packed[0] != HEADER)
    {
        ThrowDamaged();
    }
    NByteReader input(packed.subspan(1, packed.size() - 1 - TAIL_SIZE));
    std::array<quint32, 2> last{};
    std::vector<quint32> indices(indexCount);
    for(quint32& index : indices)
    {
        const quint32 number = input.ReadNumber();
        quint32& base = last[number & 1];
        base += Unfold(number >> 1);
        index = base;
    }
    return indices;
}

void NMeshoptBlock::ApplyOctahedron(std::span<quint8> vertices, size_t stride)
{
    if(stride == sizeof(qint8) * 4)
    {
        UnpackDirections<qint8>(vertices);
    }
    else if(stride == sizeof(qint16) * 4)
    {
        UnpackDirections<qint16>(vertices);
    }
    else
    {
        ThrowDamaged();
    }
}

void NMeshoptBlock::ApplyColor(std::span<quint8> vertices, size_t stride)
{
    if(stride == sizeof(quint8) * 4)
    {
        UnpackColors<quint8>(vertices);
    }
    else if(stride == sizeof(quint16) * 4)
    {
        UnpackColors<quint16>(vertices);
    }
    else
    {
        ThrowDamaged();
    }
}

void NMeshoptBlock::ApplyExponent(std::span<quint8> vertices)
{
    constexpr int MANTISSA_BITS = 24;
    constexpr int EXPONENT_BITS = 8;
    for(size_t offset = 0; offset + sizeof(quint32) <= vertices.size(); offset += sizeof(quint32))
    {
        const quint32 stored = qFromLittleEndian<quint32>(vertices.data() + offset);
        const int exponent = static_cast<qint32>(stored) >> MANTISSA_BITS;
        const qint32 mantissa = static_cast<qint32>(stored << EXPONENT_BITS) >> EXPONENT_BITS;
        qToLittleEndian(std::ldexp(static_cast<float>(mantissa), exponent), vertices.data() + offset);
    }
}

}
