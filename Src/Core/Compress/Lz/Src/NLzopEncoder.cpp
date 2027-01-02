#include "NLzopEncoder.h"

#include "NByteBuilder.h"
#include "NLzoEncoder.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_SIZE = 256 * 1024; // the same as lzop uses

}

NLzopEncoder::NLzopEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NLzopEncoder::GetBlockSize() const
{
    return CHUNK_SIZE * 4;
}

void NLzopEncoder::Begin(NByteSink& sink)
{
    constexpr quint16 VERSION = 0x1040;
    constexpr quint16 LIBRARY_VERSION = 0x20A0;
    constexpr quint16 VERSION_TO_UNPACK = 0x0940;
    constexpr quint8 METHOD = 1;           // LZO1X-1
    constexpr quint8 BEST_METHOD = 3;      // LZO1X-999
    constexpr quint32 FLAGS = 0x03000001;  // made on Unix, with the Adler-32 of the plain data
    constexpr quint32 FILE_MODE = 0100644; // a file that all can read
    constexpr quint8 MAX_LEVEL = 9;
    constexpr quint8 NORMAL_LEVEL = 5;
    const bool isBest = this->level == NPackLevel::BEST;
    NByteBuilder header;
    header.AddBe(VERSION);
    header.AddBe(LIBRARY_VERSION);
    header.AddBe(VERSION_TO_UNPACK);
    header.AddU8(isBest ? BEST_METHOD : METHOD);
    header.AddU8(isBest ? MAX_LEVEL : NORMAL_LEVEL);
    header.AddBe(FLAGS);
    header.AddBe(FILE_MODE);
    header.AddBe(quint64{ 0 }); // the time
    header.AddU8(0);            // no name
    header.AddBe(NZlibEncoder::UpdateAdler(1, header.GetBytes()));
    sink.Write(QByteArray::fromHex("894C5A4F000D0A1A0A"));
    sink.Write(header.GetBytes());
}

void NLzopEncoder::Finish(NByteSink& sink)
{
    sink.Write(QByteArray(sizeof(quint32), '\0'));
}

NOrderedPool::NStep NLzopEncoder::Encode(const std::span<const quint8> data, [[maybe_unused]] const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    NByteBuilder out;
    for(size_t pos = 0; pos < data.size(); pos += CHUNK_SIZE)
    {
        const std::span<const quint8> plain = data.subspan(pos, std::min(CHUNK_SIZE, data.size() - pos));
        const std::vector<quint8> packed = NLzoEncoder::PackBlock(plain, this->level);
        const std::span<const quint8> chunk = packed.size() < plain.size() ? std::span<const quint8>(packed) : plain;
        out.AddBe(static_cast<quint32>(plain.size()));
        out.AddBe(static_cast<quint32>(chunk.size()));
        out.AddBe(NZlibEncoder::UpdateAdler(1, plain));
        out.AddBytes(chunk);
    }
    Advance(data.size());
    return [out = std::move(out), &sink]
    {
        sink.Write(out.GetBytes());
    };
}

}
