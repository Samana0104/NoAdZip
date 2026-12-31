#include "NPngImage.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NDeflateEncoder.h"

namespace NoAdZip
{

namespace
{

void AddChunk(NByteBuilder& png, const char* name, const std::vector<quint8>& data)
{
    NByteBuilder chunk;
    chunk.AddBytes(QByteArray(name));
    chunk.AddBytes(data);
    png.AddBe(static_cast<quint32>(data.size()));
    png.AddBytes(chunk.GetBytes());
    png.AddBe(NCrc32::Update(0, chunk.GetBytes().data(), chunk.GetBytes().size()));
}

// Deflate with the header and the checksum of zlib
[[nodiscard]] std::vector<quint8> PackZlib(std::span<const quint8> data)
{
    constexpr quint16 HEADER = 0x7801;
    constexpr size_t HISTORY_SIZE = 32 * 1024;
    constexpr quint32 ADLER_BASE = 65521;
    NByteBuilder packed;
    packed.AddBe(HEADER);
    quint32 low = 1;
    quint32 high = 0;
    for(const quint8 value : data)
    {
        low = (low + value) % ADLER_BASE;
        high = (high + low) % ADLER_BASE;
    }
    for(size_t start = 0; start < data.size(); start += NDeflateEncoder::BLOCK_SIZE)
    {
        const size_t history = std::min(start, HISTORY_SIZE);
        const size_t size = std::min(NDeflateEncoder::BLOCK_SIZE, data.size() - start);
        const bool isLast = start + size == data.size();
        packed.AddBytes(NDeflateEncoder::Pack(data.subspan(start - history, history + size), history, isLast, NPackLevel::FAST));
    }
    packed.AddBe(high << 16 | low);
    return packed.GetBytes();
}

}

QByteArray NPngImage::Make(quint32 width, quint32 height, std::span<const quint8> pixels)
{
    constexpr quint8 BIT_DEPTH = 8;
    constexpr quint8 COLOR_WITH_ALPHA = 6;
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
    NByteBuilder header;
    header.AddBe(width);
    header.AddBe(height);
    header.AddU8(BIT_DEPTH);
    header.AddU8(COLOR_WITH_ALPHA);
    header.AddU8(0);
    header.AddU8(0);
    header.AddU8(0);
    NByteBuilder png;
    png.AddBytes(QByteArrayLiteral("\x89PNG\r\n\x1A\n"));
    AddChunk(png, "IHDR", header.GetBytes());
    AddChunk(png, "IDAT", PackZlib(rows));
    AddChunk(png, "IEND", {});
    const std::vector<quint8>& bytes = png.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}
