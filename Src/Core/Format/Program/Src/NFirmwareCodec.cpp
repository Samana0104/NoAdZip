#include "NFirmwareCodec.h"

#include "NArchiveError.h"
#include "NBranchDecoder.h"
#include "NBrotliDecoder.h"
#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NDeflateEncoder.h"
#include "NGamePack.h"
#include "NGzipDecoder.h"
#include "NLsbBitWriter.h"
#include "NLzhDecoder.h"
#include "NLzhEncoder.h"
#include "NLzmaDecoder.h"
#include "NLzmaFileEncoder.h"
#include "NMemorySource.h"
#include "NParallelEncoder.h"
#include "NX86Encoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BROTLI_HEADER = 16;

// The window of the larger kind, whose offsets are counted with more bits
constexpr size_t TIANO_WINDOW = 512 * 1024;
constexpr size_t TIANO_SYMBOLS = 20;
constexpr unsigned TIANO_COUNT_BITS = 5;
constexpr unsigned EFI_WINDOW_BITS = 13;
constexpr unsigned TIANO_WRITE_BITS = 16;

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

[[nodiscard]] NSourcePtr OpenLzma(const QByteArray& packed, quint64 maxSize)
{
    NByteParser parser(packed);
    const NLzmaProps props = NLzmaProps::FromByte(parser.ReadU8());
    const quint32 dictionarySize = parser.ReadLe32();
    const quint64 size = parser.ReadLe64();
    const bool hasSize = size != std::numeric_limits<quint64>::max();
    if(hasSize && size > maxSize)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint64 window = std::min<quint64>(dictionarySize, maxSize);
    NSourcePtr source = std::make_unique<NLzmaDecoder>(MakeInput(std::make_unique<NMemorySource>(parser.ReadBytes(parser.GetLeft()))), props, static_cast<quint32>(std::max<quint64>(window, NLzmaDecoder::MIN_DICTIONARY_SIZE)), hasSize ? std::optional(size) : std::nullopt);
    return source;
}

[[nodiscard]] QByteArray UnpackLzh(const QByteArray& packed, bool isLarge, quint64 maxSize)
{
    NByteParser parser(packed);
    const quint32 packedSize = parser.ReadLe32();
    const quint32 size = parser.ReadLe32();
    if(size > maxSize)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(parser.ReadBytes(packedSize)));
    const std::unique_ptr<NLzhDecoder> decoder = isLarge ? std::make_unique<NLzhDecoder>(input, TIANO_WINDOW, TIANO_SYMBOLS, TIANO_COUNT_BITS, size)
                                                         : std::make_unique<NLzhDecoder>(input, EFI_WINDOW_BITS, size);
    QByteArray data = NGamePack::ReadAll(*decoder, maxSize);
    if(data.size() != static_cast<qsizetype>(size))
    {
        ThrowDamaged();
    }
    return data;
}

// Only the container, without making the data smaller
[[nodiscard]] QByteArray MakeBrotli(const QByteArray& data)
{
    constexpr qsizetype BLOCK_SIZE = 65536;
    constexpr unsigned SIZE_BITS = 16;
    NByteBuilder out;
    out.AddLe(static_cast<quint64>(data.size()));
    out.AddLe(static_cast<quint64>(BLOCK_SIZE)); // memory for unpacking
    NLsbBitWriter bits;
    bits.Write(0, 1); // a window of 64 KiB
    for(qsizetype start = 0; start < data.size(); start += BLOCK_SIZE)
    {
        const qsizetype size = std::min(BLOCK_SIZE, data.size() - start);
        bits.Write(0, 1); // not the last block
        bits.Write(0, 2); // the size has 16 bits
        bits.Write(static_cast<quint32>(size - 1), SIZE_BITS);
        bits.Write(1, 1); // stored
        bits.Align();
        bits.WriteBytes(ToSpan(data).subspan(static_cast<size_t>(start), static_cast<size_t>(size)));
    }
    bits.Write(3, 2); // the last block, which is empty
    bits.Align();
    out.AddBytes(bits.GetBytes());
    return QByteArray(out.GetBytes());
}

}

QByteArray NFirmwareCodec::Unpack(NFirmwareParts::NMethod method, const QByteArray& packed, quint64 maxSize)
{
    using NMethod = NFirmwareParts::NMethod;
    QByteArray data;
    switch(method)
    {
    case NMethod::STORED:
    case NMethod::CRC:
        data = packed;
        break;
    case NMethod::EFI:
        data = UnpackLzh(packed, false, maxSize);
        break;
    case NMethod::TIANO:
        data = UnpackLzh(packed, true, maxSize);
        break;
    case NMethod::LZMA:
        data = NGamePack::ReadAll(*OpenLzma(packed, maxSize), maxSize);
        break;
    case NMethod::LZMA_X86:
    {
        NBranchDecoder decoder(OpenLzma(packed, maxSize), NBranchKind::X86);
        data = NGamePack::ReadAll(decoder, maxSize);
        break;
    }
    case NMethod::BROTLI:
    {
        NByteParser parser(packed);
        parser.Skip(BROTLI_HEADER);
        NBrotliDecoder decoder(MakeInput(std::make_unique<NMemorySource>(parser.ReadBytes(parser.GetLeft()))));
        data = NGamePack::ReadAll(decoder, maxSize);
        break;
    }
    case NMethod::GZIP:
    {
        NGzipDecoder decoder(MakeInput(std::make_unique<NMemorySource>(packed)));
        data = NGamePack::ReadAll(decoder, maxSize);
        break;
    }
    }
    return data;
}

QByteArray NFirmwareCodec::Pack(NFirmwareParts::NMethod method, const QByteArray& data, NPackLevel level)
{
    using NMethod = NFirmwareParts::NMethod;
    QByteArray packed;
    switch(method)
    {
    case NMethod::STORED:
    case NMethod::CRC:
        packed = data;
        break;
    case NMethod::EFI:
    case NMethod::TIANO:
    {
        const bool isLarge = method == NMethod::TIANO;
        NLzhEncoder encoder(level, NLzhEncoder::GetStyle(isLarge ? TIANO_WRITE_BITS : EFI_WINDOW_BITS));
        std::vector<quint8> body = NParallelEncoder::Pack(ToSpan(data), encoder);
        body.push_back(0); // the decoder of the firmware reads ahead
        NByteBuilder out;
        out.AddLe(static_cast<quint32>(body.size()));
        out.AddLe(static_cast<quint32>(data.size()));
        out.AddBytes(body);
        packed = QByteArray(out.GetBytes());
        break;
    }
    case NMethod::LZMA:
    case NMethod::LZMA_X86:
    {
        QByteArray code = data;
        if(method == NMethod::LZMA_X86)
        {
            NX86Encoder filter(std::make_unique<NMemorySource>(data));
            code = NGamePack::ReadAll(filter, static_cast<quint64>(data.size()));
        }
        NLzmaFileEncoder encoder(level);
        packed = QByteArray(NParallelEncoder::Pack(ToSpan(code), encoder));
        break;
    }
    case NMethod::BROTLI:
        packed = MakeBrotli(data);
        break;
    case NMethod::GZIP:
    {
        NGzipEncoder encoder(level, {}, 0);
        packed = QByteArray(NParallelEncoder::Pack(ToSpan(data), encoder));
        break;
    }
    }
    return packed;
}

}
