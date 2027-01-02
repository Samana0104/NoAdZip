#include "NFontGlyphs.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BOX_SIZE = 8;
constexpr quint64 MAX_SIZE = 256 * 1024 * 1024;

void AddShort(QByteArray& out, const int value)
{
    std::array<char, sizeof(quint16)> bytes;
    qToBigEndian(static_cast<quint16>(value), bytes.data());
    out.append(bytes.data(), bytes.size());
}

[[nodiscard]] bool GetBit(const QByteArray& bits, const size_t index)
{
    return (static_cast<quint8>(bits[static_cast<qsizetype>(index / 8)]) & (0x80 >> (index % 8))) != 0;
}

}

quint16 NFontGlyphs::ReadShort(NByteParser& parser)
{
    constexpr quint8 WHOLE = 253;
    constexpr quint8 MORE_TWICE = 254;
    constexpr quint8 MORE = 255;
    const quint8 code = parser.ReadU8();
    quint16 value = code;
    switch(code)
    {
    case WHOLE:
        value = parser.ReadBe16();
        break;
    case MORE:
        value = static_cast<quint16>(WHOLE + parser.ReadU8());
        break;
    case MORE_TWICE:
        value = static_cast<quint16>(2 * WHOLE + parser.ReadU8());
        break;
    default:
        break;
    }
    return value;
}

NFontGlyphs::NFontGlyphs(const QByteArray& packed)
{
    constexpr quint16 HAS_OVERLAPS = 1;
    constexpr quint16 JOINED = 0xFFFF;
    NByteParser parser(packed);
    parser.Skip(sizeof(quint16));
    const quint16 flags = parser.ReadBe16();
    const size_t glyphCount = parser.ReadBe16();
    const bool isLong = parser.ReadBe16() != 0;
    std::array<quint32, 7> sizes{};
    for(quint32& size : sizes)
    {
        size = parser.ReadBe32();
    }
    const auto read = [&parser](const quint64 size)
    {
        return NByteParser(parser.ReadBytes(size));
    };
    NStreams streams{ read(sizes[0]), read(sizes[1]), read(sizes[2]), read(sizes[3]), read(sizes[4]), read(sizes[5]), read(sizes[6]) };
    const QByteArray boxBits = streams.boxes.ReadBytes((glyphCount + 31) / 32 * sizeof(quint32));
    const QByteArray overlapBits = (flags & HAS_OVERLAPS) != 0 ? parser.ReadBytes((glyphCount + 7) / 8) : QByteArray();

    std::vector<quint32> starts;
    for(size_t glyph = 0; glyph < glyphCount; glyph++)
    {
        starts.push_back(static_cast<quint32>(this->glyphs.size()));
        const quint16 contourCount = streams.contours.ReadBe16();
        const QByteArray box = GetBit(boxBits, glyph) ? streams.boxes.ReadBytes(BOX_SIZE) : QByteArray();
        const qsizetype start = this->glyphs.size();
        if(contourCount == JOINED)
        {
            ReadJoined(streams, box);
        }
        else if(contourCount > 0)
        {
            ReadSimple(streams, contourCount, box, !overlapBits.isEmpty() && GetBit(overlapBits, glyph));
        }
        else if(!box.isEmpty())
        {
            ThrowDamaged();
        }
        constexpr qsizetype LEFT_POS = 2;
        this->leftSides.push_back(this->glyphs.size() > start ? qFromBigEndian<qint16>(this->glyphs.constData() + start + LEFT_POS) : qint16{ 0 });
        const qsizetype alignment = isLong ? 4 : 2;
        this->glyphs.append((alignment - this->glyphs.size() % alignment) % alignment, '\0');
        if(static_cast<quint64>(this->glyphs.size()) > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    starts.push_back(static_cast<quint32>(this->glyphs.size()));
    if(!isLong && starts.back() / 2 > std::numeric_limits<quint16>::max())
    {
        ThrowDamaged();
    }
    for(const quint32 start : starts)
    {
        if(isLong)
        {
            AddShort(this->places, static_cast<int>(start >> 16));
            AddShort(this->places, static_cast<int>(start & 0xFFFF));
        }
        else
        {
            AddShort(this->places, static_cast<int>(start / 2));
        }
    }
}

const QByteArray& NFontGlyphs::GetGlyphs() const
{
    return this->glyphs;
}

const QByteArray& NFontGlyphs::GetPlaces() const
{
    return this->places;
}

// A glyph that is made of others
void NFontGlyphs::ReadJoined(NStreams& streams, const QByteArray& box)
{
    constexpr quint16 HAS_LARGE_OFFSETS = 0x0001;
    constexpr quint16 HAS_SCALE = 0x0008;
    constexpr quint16 HAS_MORE = 0x0020;
    constexpr quint16 HAS_TWO_SCALES = 0x0040;
    constexpr quint16 HAS_MATRIX = 0x0080;
    constexpr quint16 HAS_CODE = 0x0100;
    if(box.isEmpty())
    {
        ThrowDamaged();
    }
    AddShort(this->glyphs, -1);
    this->glyphs += box;
    bool hasCode = false;
    bool hasMore = true;
    while(hasMore)
    {
        const quint16 flags = streams.parts.ReadBe16();
        quint64 size = sizeof(quint16) + ((flags & HAS_LARGE_OFFSETS) != 0 ? 4 : 2);
        size += (flags & HAS_SCALE) != 0 ? 2 : (flags & HAS_TWO_SCALES) != 0 ? 4
                                           : (flags & HAS_MATRIX) != 0       ? 8
                                                                             : 0;
        AddShort(this->glyphs, flags);
        this->glyphs += streams.parts.ReadBytes(size);
        hasCode = hasCode || (flags & HAS_CODE) != 0;
        hasMore = (flags & HAS_MORE) != 0;
    }
    if(hasCode)
    {
        const quint16 size = ReadShort(streams.glyphs);
        AddShort(this->glyphs, size);
        this->glyphs += streams.code.ReadBytes(size);
    }
}

// The way from one point to the next. The flags say how many bits each direction has.
NFontGlyphs::NPoint NFontGlyphs::ReadStep(NStreams& streams)
{
    constexpr quint8 IS_OFF_CURVE = 0x80;
    constexpr int ONLY_Y = 10; // the first kind after this one
    constexpr int ONLY_X = 20;
    constexpr int ONE_BYTE = 84;
    constexpr int TWO_BYTES = 120;
    constexpr int THREE_BYTES = 124;
    const quint8 flags = streams.flags.ReadU8();
    const int kind = flags & ~IS_OFF_CURVE;
    const auto sign = [flags](const int value, const int bit)
    {
        return ((flags >> bit) & 1) != 0 ? value : -value;
    };
    NByteParser& bytes = streams.glyphs;
    const int first = bytes.ReadU8();
    NPoint step{ 0, 0, (flags & IS_OFF_CURVE) == 0 };
    if(kind < ONLY_Y)
    {
        step.y = sign(((kind & 14) << 7) + first, 0);
    }
    else if(kind < ONLY_X)
    {
        step.x = sign((((kind - ONLY_Y) & 14) << 7) + first, 0);
    }
    else if(kind < ONE_BYTE)
    {
        const int base = kind - ONLY_X;
        step.x = sign(1 + (base & 0x30) + (first >> 4), 0);
        step.y = sign(1 + ((base & 0x0C) << 2) + (first & 0x0F), 1);
    }
    else if(kind < TWO_BYTES)
    {
        const int base = kind - ONE_BYTE;
        step.x = sign(1 + (base / 12 << 8) + first, 0);
        step.y = sign(1 + (base % 12 >> 2 << 8) + bytes.ReadU8(), 1);
    }
    else if(kind < THREE_BYTES)
    {
        const int second = bytes.ReadU8();
        step.x = sign((first << 4) + (second >> 4), 0);
        step.y = sign(((second & 0x0F) << 8) + bytes.ReadU8(), 1);
    }
    else
    {
        step.x = sign((first << 8) + bytes.ReadU8(), 0);
        step.y = sign(bytes.ReadBe16(), 1);
    }
    return step;
}

void NFontGlyphs::ReadSimple(NStreams& streams, const size_t contourCount, const QByteArray& box, const bool hasOverlap)
{
    std::vector<quint16> ends;
    quint32 pointCount = 0;
    for(size_t contour = 0; contour < contourCount; contour++)
    {
        pointCount += ReadShort(streams.points);
        ends.push_back(static_cast<quint16>(pointCount - 1));
    }
    if(pointCount > std::numeric_limits<quint16>::max())
    {
        ThrowDamaged();
    }
    std::vector<NPoint> steps;
    NPoint place;
    std::array<int, 4> bounds{ 0, 0, 0, 0 }; // left, bottom, right, top
    for(quint32 index = 0; index < pointCount; index++)
    {
        const NPoint step = ReadStep(streams);
        steps.push_back(step);
        place.x += step.x;
        place.y += step.y;
        bounds = index == 0 ? std::array<int, 4>{ place.x, place.y, place.x, place.y } : std::array<int, 4>{ std::min(bounds[0], place.x), std::min(bounds[1], place.y), std::max(bounds[2], place.x), std::max(bounds[3], place.y) };
    }
    AddShort(this->glyphs, static_cast<int>(contourCount));
    if(box.isEmpty())
    {
        for(const int bound : bounds)
        {
            AddShort(this->glyphs, bound);
        }
    }
    this->glyphs += box;
    for(const quint16 end : ends)
    {
        AddShort(this->glyphs, end);
    }
    const quint16 codeSize = ReadShort(streams.glyphs);
    AddShort(this->glyphs, codeSize);
    this->glyphs += streams.code.ReadBytes(codeSize);
    WritePoints(steps, hasOverlap);
}

void NFontGlyphs::WritePoints(const std::vector<NPoint>& steps, const bool hasOverlap)
{
    constexpr quint8 IS_ON_CURVE = 0x01;
    constexpr quint8 IS_X_SHORT = 0x02;
    constexpr quint8 IS_Y_SHORT = 0x04;
    constexpr quint8 IS_REPEATED = 0x08;
    constexpr quint8 IS_X_SAME = 0x10; // or more than zero, if it is short
    constexpr quint8 IS_Y_SAME = 0x20;
    constexpr quint8 IS_OVERLAPPING = 0x40;
    constexpr int MAX_SHORT = 255;
    constexpr quint8 MAX_REPEAT = 255;
    QByteArray xPart;
    QByteArray yPart;
    const auto add = [](QByteArray& part, const int value, const quint8 isShort, const quint8 isSame)
    {
        quint8 flags = 0;
        if(value == 0)
        {
            flags = isSame;
        }
        else if(std::abs(value) <= MAX_SHORT)
        {
            part += static_cast<char>(std::abs(value));
            flags = static_cast<quint8>(isShort | (value > 0 ? isSame : 0));
        }
        else
        {
            AddShort(part, value);
        }
        return flags;
    };
    std::optional<quint8> last;
    quint8 repeat = 0;
    const auto addRepeat = [&]
    {
        if(repeat > 0)
        {
            this->glyphs.back() = static_cast<char>(*last | IS_REPEATED);
            this->glyphs += static_cast<char>(repeat);
            repeat = 0;
        }
    };
    for(size_t index = 0; index < steps.size(); index++)
    {
        const NPoint& step = steps[index];
        quint8 flags = step.isOnCurve ? IS_ON_CURVE : 0;
        flags |= hasOverlap && index == 0 ? IS_OVERLAPPING : 0;
        flags |= add(xPart, step.x, IS_X_SHORT, IS_X_SAME);
        flags |= add(yPart, step.y, IS_Y_SHORT, IS_Y_SAME);
        if(last == flags && repeat < MAX_REPEAT)
        {
            repeat++;
            continue;
        }
        addRepeat();
        this->glyphs += static_cast<char>(flags);
        last = flags;
    }
    addRepeat();
    this->glyphs += xPart;
    this->glyphs += yPart;
}

QByteArray NFontGlyphs::MakeMetrics(const QByteArray& packedMetrics, const size_t widthCount) const
{
    constexpr quint8 HAS_NO_SIDES = 1;
    constexpr quint8 HAS_NO_LATER_SIDES = 2; // of glyphs without a width of their own
    NByteParser parser(packedMetrics);
    const quint8 flags = parser.ReadU8();
    if(widthCount == 0 || widthCount > this->leftSides.size())
    {
        ThrowDamaged();
    }
    std::vector<quint16> widths;
    for(size_t index = 0; index < widthCount; index++)
    {
        widths.push_back(parser.ReadBe16());
    }
    QByteArray metrics;
    for(size_t index = 0; index < this->leftSides.size(); index++)
    {
        const bool hasWidth = index < widthCount;
        if(hasWidth)
        {
            AddShort(metrics, widths[index]);
        }
        const bool isMissing = (flags & (hasWidth ? HAS_NO_SIDES : HAS_NO_LATER_SIDES)) != 0;
        AddShort(metrics, isMissing ? this->leftSides[index] : static_cast<qint16>(parser.ReadBe16()));
    }
    return metrics;
}

}
