#include "NBlockCompressor.h"

#include "NDeflateEncoder.h"
#include "NLz4Encoder.h"
#include "NLzmaPacker.h"
#include "NLzoEncoder.h"
#include "NParallelEncoder.h"
#include "NZlibEncoder.h"
#include "NZstdEncoder.h"

namespace NoAdZip
{

std::vector<quint8> NBlockCompressor::Pack(NBlockMethod method, std::span<const quint8> data, NPackLevel level)
{
    std::vector<quint8> packed;
    switch(method)
    {
    case NBlockMethod::ZLIB:
        packed = NZlibEncoder::Pack(data, level);
        break;
    case NBlockMethod::DEFLATE:
    {
        NDeflateEncoder encoder(level);
        packed = NParallelEncoder::Pack(data, encoder);
        break;
    }
    case NBlockMethod::LZ4:
        packed = NLz4Encoder::PackBlock(data, level);
        break;
    case NBlockMethod::LZO:
        packed = NLzoEncoder::PackBlock(data, level);
        break;
    case NBlockMethod::ZSTD:
    case NBlockMethod::ZSTD_BARE:
    {
        constexpr ptrdiff_t MAGIC_SIZE = 4;
        NZstdEncoder encoder(level);
        packed = NParallelEncoder::Pack(data, encoder);
        if(method == NBlockMethod::ZSTD_BARE)
        {
            packed.erase(packed.begin(), packed.begin() + MAGIC_SIZE);
        }
        break;
    }
    case NBlockMethod::LZMA_MICRO:
    {
        // The first byte of LZMA is always 0. Here it holds the settings.
        const NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(level);
        packed = NLzmaPacker(data, settings).PackLzma(false);
        packed.front() = static_cast<quint8>(~settings.props.ToByte());
        break;
    }
    default:
        break;
    }
    return packed;
}

}
