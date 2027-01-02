#include "NPngImage.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NCrc32.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "\x89PNG\r\n\x1A\n" };
constexpr size_t MAX_CHANNELS = 4;

enum class NColorKind : quint8
{
    GRAY = 0,
    COLOR = 2,
    PALETTE = 3,
    GRAY_ALPHA = 4,
    COLOR_ALPHA = 6
};

struct NHeader
{
    quint32 width = 0;
    quint32 height = 0;
    size_t depth = 0; // bits of a channel
    NColorKind kind = NColorKind::GRAY;
    bool isInterlaced = false;
    QByteArray palette;
    QByteArray alpha; // of the colors in the palette, or the color without alpha

    [[nodiscard]] size_t GetChannels() const
    {
        size_t channels = 1;
        switch(this->kind)
        {
        case NColorKind::COLOR:
            channels = 3;
            break;
        case NColorKind::GRAY_ALPHA:
            channels = 2;
            break;
        case NColorKind::COLOR_ALPHA:
            channels = MAX_CHANNELS;
            break;
        default:
            break;
        }
        return channels;
    }
};

// Which pixels are in one of the rounds. Without rounds there is one with all of them.
struct NRound
{
    quint32 x = 0;
    quint32 y = 0;
    quint32 stepX = 1;
    quint32 stepY = 1;
};

[[nodiscard]] NHeader ReadHeader(NByteParser& parser)
{
    constexpr quint32 MAX_SIDE = 65535;
    constexpr quint64 MAX_PIXELS = 256ULL * 1024 * 1024;
    constexpr size_t MAX_DEPTH = 16;
    NHeader header;
    header.width = parser.ReadBe32();
    header.height = parser.ReadBe32();
    header.depth = parser.ReadU8();
    header.kind = static_cast<NColorKind>(parser.ReadU8());
    parser.Skip(2); // the only ways of packing and filtering
    header.isInterlaced = parser.ReadU8() != 0;
    const bool isKnown = header.kind == NColorKind::GRAY || header.kind == NColorKind::COLOR || header.kind == NColorKind::PALETTE || header.kind == NColorKind::GRAY_ALPHA || header.kind == NColorKind::COLOR_ALPHA;
    if(!isKnown || header.width == 0 || header.height == 0 || !std::has_single_bit(header.depth) || header.depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    if(header.width > MAX_SIDE || header.height > MAX_SIDE || quint64{ header.width } * header.height > MAX_PIXELS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return header;
}

[[nodiscard]] int Guess(quint8 filter, int left, int up, int corner)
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

// Adds what a filter says about a row from the bytes on the left and above.
void Restore(quint8 filter, std::span<quint8> row, std::span<const quint8> above, size_t step)
{
    constexpr quint8 LAST_FILTER = 4;
    if(filter > LAST_FILTER)
    {
        ThrowDamaged();
    }
    for(size_t index = 0; index < row.size(); index++)
    {
        const int left = index >= step ? row[index - step] : 0;
        const int corner = index >= step ? above[index - step] : 0;
        row[index] = static_cast<quint8>(row[index] + Guess(filter, left, above[index], corner));
    }
}

// A channel with 1 to 16 bits. Only the first 8 are kept, and small numbers are not stretched.
[[nodiscard]] quint8 GetChannel(std::span<const quint8> row, size_t number, size_t depth)
{
    constexpr size_t BYTE_BITS = 8;
    quint8 value = 0;
    if(depth >= BYTE_BITS)
    {
        value = row[number * (depth / BYTE_BITS)];
    }
    else
    {
        const size_t bit = number * depth;
        value = static_cast<quint8>(row[bit / BYTE_BITS] >> (BYTE_BITS - depth - bit % BYTE_BITS) & ((1U << depth) - 1));
    }
    return value;
}

[[nodiscard]] std::array<quint8, NPngImage::PIXEL_SIZE> MakePixel(const NHeader& header, std::span<const quint8> row, size_t x)
{
    constexpr quint8 FULL = 255;
    constexpr size_t BYTE_BITS = 8;
    constexpr qsizetype COLOR_SIZE = 3;
    const size_t count = header.GetChannels();
    std::array<quint8, MAX_CHANNELS> channels{};
    for(size_t channel = 0; channel < count; channel++)
    {
        channels[channel] = GetChannel(row, x * count + channel, header.depth);
    }
    std::array<quint8, NPngImage::PIXEL_SIZE> pixel{ channels[0], channels[1], channels[2], FULL };
    if(header.kind == NColorKind::PALETTE)
    {
        const qsizetype place = channels[0] * COLOR_SIZE;
        if(place + COLOR_SIZE > header.palette.size())
        {
            ThrowDamaged();
        }
        std::copy_n(header.palette.begin() + place, COLOR_SIZE, pixel.begin());
        pixel[3] = channels[0] < header.alpha.size() ? static_cast<quint8>(header.alpha[channels[0]]) : FULL;
    }
    else if(count < 3)
    {
        const int most = header.depth < BYTE_BITS ? (1 << header.depth) - 1 : FULL;
        const quint8 gray = static_cast<quint8>(channels[0] * FULL / most);
        pixel = { gray, gray, gray, count == 2 ? channels[1] : FULL };
    }
    else if(count == MAX_CHANNELS)
    {
        pixel[3] = channels[3];
    }
    return pixel;
}

void AddChunk(NByteBuilder& png, const char* name, const std::vector<quint8>& data)
{
    NByteBuilder chunk;
    chunk.AddBytes(QByteArray(name));
    chunk.AddBytes(data);
    png.AddBe(static_cast<quint32>(data.size()));
    png.AddBytes(chunk.GetBytes());
    png.AddBe(NCrc32::Update(0, chunk.GetBytes().data(), chunk.GetBytes().size()));
}

// Adds a row with the filter that leaves the smallest numbers.
void AddFiltered(std::vector<quint8>& rows, std::span<const quint8> line, std::span<const quint8> above, size_t step)
{
    constexpr std::array<quint8, 3> FILTERS{ 1, 2, 4 };
    std::vector<quint8> best;
    std::vector<quint8> filtered(line.size());
    quint8 bestFilter = 0;
    quint64 bestSum = std::numeric_limits<quint64>::max();
    for(const quint8 filter : FILTERS)
    {
        quint64 sum = 0;
        for(size_t index = 0; index < line.size(); index++)
        {
            const int left = index >= step ? line[index - step] : 0;
            const int corner = index >= step ? above[index - step] : 0;
            filtered[index] = static_cast<quint8>(line[index] - Guess(filter, left, above[index], corner));
            sum += static_cast<quint64>(std::abs(static_cast<qint8>(filtered[index])));
        }
        if(sum < bestSum)
        {
            best = filtered;
            bestFilter = filter;
            bestSum = sum;
        }
    }
    rows.push_back(bestFilter);
    rows.insert(rows.end(), best.begin(), best.end());
}

// rows: with a filter in front of each
[[nodiscard]] QByteArray Build(quint32 width, quint32 height, quint8 depth, quint8 color, const QByteArray& palette, const std::vector<quint8>& rows)
{
    NByteBuilder header;
    header.AddBe(width);
    header.AddBe(height);
    header.AddU8(depth);
    header.AddU8(color);
    header.AddU8(0);
    header.AddU8(0);
    header.AddU8(0);
    NByteBuilder png;
    png.AddBytes(MAGIC.toByteArray());
    AddChunk(png, "IHDR", header.GetBytes());
    if(!palette.isEmpty())
    {
        AddChunk(png, "PLTE", { palette.begin(), palette.end() });
    }
    AddChunk(png, "IDAT", NZlibEncoder::Pack(rows, NPackLevel::FAST));
    AddChunk(png, "IEND", {});
    const std::vector<quint8>& bytes = png.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}

std::optional<NPixels> NPngImage::Read(const QByteArray& png, const quint64 maxPixels)
{
    constexpr quint64 CRC_SIZE = sizeof(quint32);
    constexpr quint64 CHUNK_HEAD_SIZE = sizeof(quint32) * 2;
    constexpr size_t BYTE_BITS = 8;
    constexpr std::array<NRound, 7> ROUNDS{ { { 0, 0, 8, 8 }, { 4, 0, 8, 8 }, { 0, 4, 4, 8 }, { 2, 0, 4, 4 }, { 0, 2, 2, 4 }, { 1, 0, 2, 2 }, { 0, 1, 1, 2 } } };
    constexpr std::array<NRound, 1> ALL{};
    if(!png.startsWith(MAGIC))
    {
        return std::nullopt;
    }
    NByteParser parser(png);
    parser.Skip(static_cast<quint64>(MAGIC.size()));
    NHeader header;
    QByteArray packed;
    while(parser.GetLeft() >= CHUNK_HEAD_SIZE)
    {
        const quint32 size = parser.ReadBe32();
        const QByteArray name = parser.ReadBytes(sizeof(quint32));
        const QByteArray data = parser.ReadBytes(size);
        parser.Skip(std::min(CRC_SIZE, parser.GetLeft()));
        if(name == "IHDR")
        {
            NByteParser inner(data);
            header = ReadHeader(inner);
        }
        else if(name == "PLTE")
        {
            header.palette = data;
        }
        else if(name == "tRNS")
        {
            header.alpha = data;
        }
        else if(name == "IDAT")
        {
            packed += data;
        }
    }
    if(header.width == 0)
    {
        ThrowDamaged();
    }

    if(quint64{ header.width } * header.height > maxPixels)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NPixels pixels;
    pixels.width = header.width;
    pixels.height = header.height;
    pixels.data.resize(size_t{ header.width } * header.height * PIXEL_SIZE);
    const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(packed));
    const size_t pixelBits = header.GetChannels() * header.depth;
    for(const NRound& round : header.isInterlaced ? std::span<const NRound>(ROUNDS) : std::span<const NRound>(ALL))
    {
        const quint32 width = header.width > round.x ? (header.width - round.x + round.stepX - 1) / round.stepX : 0;
        if(width == 0)
        {
            continue;
        }
        std::vector<quint8> row((width * pixelBits + BYTE_BITS - 1) / BYTE_BITS);
        std::vector<quint8> above(row.size());
        for(quint32 y = round.y; y < header.height; y += round.stepY)
        {
            quint8 filter = 0;
            source->ReadExact(&filter, sizeof(filter));
            source->ReadExact(row.data(), row.size());
            Restore(filter, row, above, std::max<size_t>(pixelBits / BYTE_BITS, 1));
            for(quint32 x = 0; x < width; x++)
            {
                const std::array<quint8, PIXEL_SIZE> pixel = MakePixel(header, row, x);
                const size_t place = (size_t{ y } * header.width + round.x + size_t{ x } * round.stepX) * PIXEL_SIZE;
                std::ranges::copy(pixel, pixels.data.begin() + static_cast<ptrdiff_t>(place));
            }
            above.swap(row);
        }
    }
    return pixels;
}

QByteArray NPngImage::Make(quint32 width, quint32 height, std::span<const quint8> pixels)
{
    constexpr quint8 BIT_DEPTH = 8;
    const size_t rowSize = width * PIXEL_SIZE;
    if(width == 0 || height == 0 || pixels.size() / rowSize < height)
    {
        ThrowDamaged();
    }
    std::vector<quint8> rows;
    rows.reserve((rowSize + 1) * height);
    for(size_t row = 0; row < height; row++)
    {
        const std::span<const quint8> line = pixels.subspan(row * rowSize, rowSize);
        rows.push_back(0); // no filter
        rows.insert(rows.end(), line.begin(), line.end());
    }
    const QByteArray png = Build(width, height, BIT_DEPTH, static_cast<quint8>(NColorKind::COLOR_ALPHA), {}, rows);
    return png;
}

size_t NPngRows::GetRowSize() const
{
    constexpr size_t BYTE_BITS = 8;
    const size_t channels = this->color == NColor::COLOR ? 3 : 1;
    return (this->width * channels * this->depth + BYTE_BITS - 1) / BYTE_BITS;
}

QByteArray NPngImage::Make(const NPngRows& picture)
{
    constexpr unsigned BYTE_BITS = 8;
    const size_t rowSize = picture.GetRowSize();
    if(picture.width == 0 || picture.height == 0 || picture.rows.size() / rowSize < picture.height)
    {
        ThrowDamaged();
    }
    const bool canFilter = picture.depth >= BYTE_BITS && picture.color != NPngRows::NColor::PALETTE;
    const size_t step = picture.depth / BYTE_BITS * (picture.color == NPngRows::NColor::COLOR ? 3 : 1);
    std::vector<quint8> rows;
    rows.reserve((rowSize + 1) * picture.height);
    std::vector<quint8> above(rowSize);
    for(size_t row = 0; row < picture.height; row++)
    {
        const std::span<const quint8> line = picture.rows.subspan(row * rowSize, rowSize);
        if(canFilter)
        {
            AddFiltered(rows, line, above, step);
            above.assign(line.begin(), line.end());
        }
        else
        {
            rows.push_back(0);
            rows.insert(rows.end(), line.begin(), line.end());
        }
    }
    const QByteArray png = Build(picture.width, picture.height, static_cast<quint8>(picture.depth), static_cast<quint8>(picture.color), picture.palette, rows);
    return png;
}

}
