#include "N7zFolder.h"

#include <QtEndian>

#include "NBcj2Decoder.h"
#include "NBranchDecoder.h"
#include "NBzip2Decoder.h"
#include "NChainSource.h"
#include "NDeltaDecoder.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NLz4Decoder.h"
#include "NLzma2Decoder.h"
#include "NPpmd7Decoder.h"
#include "NStreamSplitter.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 METHOD_COPY = 0x00;
constexpr quint64 METHOD_DELTA = 0x03;
constexpr quint64 METHOD_LZMA2 = 0x21;
constexpr quint64 METHOD_LZMA = 0x030101;
constexpr quint64 METHOD_PPMD = 0x030401;
constexpr quint64 METHOD_DEFLATE = 0x040108;
constexpr quint64 METHOD_DEFLATE64 = 0x040109;
constexpr quint64 METHOD_BZIP2 = 0x040202;
constexpr quint64 METHOD_BCJ2 = 0x0303011B;
constexpr quint64 METHOD_ZSTD = 0x04F71101;
constexpr quint64 METHOD_LZ4 = 0x04F71104;
constexpr quint64 METHOD_AES = 0x06F10701;
constexpr quint32 BCJ2_INPUT_COUNT = 4;

constexpr qsizetype LZMA_PROPS_SIZE = 5;
constexpr qsizetype PPMD_PROPS_SIZE = 5;

std::optional<NBranchKind> GetBranchKind(quint64 method)
{
    std::optional<NBranchKind> kind;
    switch(method)
    {
    case 0x04:
    case 0x03030103:
        kind = NBranchKind::X86;
        break;
    case 0x05:
    case 0x03030205:
        kind = NBranchKind::POWERPC;
        break;
    case 0x06:
    case 0x03030401:
        kind = NBranchKind::IA64;
        break;
    case 0x07:
    case 0x03030501:
        kind = NBranchKind::ARM;
        break;
    case 0x08:
    case 0x03030701:
        kind = NBranchKind::ARM_THUMB;
        break;
    case 0x09:
    case 0x03030805:
        kind = NBranchKind::SPARC;
        break;
    case 0x0A:
        kind = NBranchKind::ARM64;
        break;
    case 0x0B:
        kind = NBranchKind::RISCV;
        break;
    default:
        break;
    }
    return kind;
}

void CheckProps(const N7zCoder& coder, qsizetype size)
{
    if(coder.props.size() < size)
    {
        ThrowDamaged();
    }
}

NSourcePtr OpenAes(const N7zCoder& coder, NSourcePtr input, const QString& password, NKeyMaker& keys)
{
    constexpr quint8 ROUND_BITS_MASK = 0x3F;
    CheckProps(coder, 2);
    const quint8 first = static_cast<quint8>(coder.props.at(0));
    const quint8 second = static_cast<quint8>(coder.props.at(1));
    const qsizetype saltSize = (first >> 7) + (second >> 4);
    const qsizetype startSize = ((first >> 6) & 1) + (second & 0xF);
    CheckProps(coder, 2 + saltSize + startSize);
    const QByteArray key = keys.Make7z(password, coder.props.sliced(2, saltSize), first & ROUND_BITS_MASK);
    NSourcePtr source = std::make_unique<NChainSource>(std::move(input), key, coder.props.sliced(2 + saltSize, startSize));
    return source;
}

// The window does not have to be larger than the data.
quint32 GetDictionarySize(const N7zCoder& coder)
{
    quint32 size = 0;
    if(coder.method == METHOD_LZMA)
    {
        CheckProps(coder, LZMA_PROPS_SIZE);
        size = qFromLittleEndian<quint32>(coder.props.constData() + 1);
    }
    else if(coder.method == METHOD_LZMA2)
    {
        CheckProps(coder, 1);
        size = NLzma2Decoder::GetDictionarySize(static_cast<quint8>(coder.props.at(0)));
    }
    return static_cast<quint32>(std::min<quint64>(size, coder.size));
}

}

NSourcePtr N7zFolder::Open(const NFileReaderPtr& file, const NKeyMakerPtr& keys) const
{
    NSourcePtr source = OpenCoder(file, keys, this->mainCoder);
    return source;
}

quint64 N7zFolder::GetSize() const
{
    return this->coders[this->mainCoder].size;
}

quint64 N7zFolder::GetMemory() const
{
    quint64 memory = 0;
    for(const N7zCoder& coder : this->coders)
    {
        if(coder.method == METHOD_PPMD && coder.props.size() >= PPMD_PROPS_SIZE)
        {
            memory += qFromLittleEndian<quint32>(coder.props.constData() + 1);
        }
        else if((coder.method == METHOD_LZMA && coder.props.size() >= LZMA_PROPS_SIZE) || (coder.method == METHOD_LZMA2 && !coder.props.isEmpty()))
        {
            const quint64 dictionarySize = GetDictionarySize(coder);
            memory += dictionarySize + dictionarySize / 2;
        }
    }
    return memory;
}

bool N7zFolder::IsEncrypted() const
{
    const bool isEncrypted = std::ranges::find(this->coders, METHOD_AES, &N7zCoder::method) != this->coders.end();
    return isEncrypted;
}

void N7zFolder::Check() const
{
    size_t count = 0;
    CountCoders(this->mainCoder, count);
    if(count != this->coders.size())
    {
        ThrowDamaged();
    }
}

void N7zFolder::CountCoders(size_t index, size_t& count) const
{
    count++;
    if(count > this->coders.size())
    {
        ThrowDamaged(); // the coders are connected in a circle
    }
    const N7zCoder& coder = this->coders[index];
    for(quint32 input = 0; input < coder.inputCount; input++)
    {
        const std::optional<size_t> next = this->inputCoders[coder.firstInput + input];
        if(next)
        {
            CountCoders(*next, count);
        }
    }
}

NSourcePtr N7zFolder::OpenInput(const NFileReaderPtr& file, const NKeyMakerPtr& keys, size_t input) const
{
    NSourcePtr source;
    const std::optional<size_t> coder = this->inputCoders[input];
    if(coder)
    {
        source = OpenCoder(file, keys, *coder);
    }
    else
    {
        const N7zPackedStream& stream = this->packedStreams[this->inputStreams[input]];
        source = std::make_unique<NFileSource>(file, stream.offset, stream.size);
    }
    return source;
}

NSourcePtr N7zFolder::OpenCoder(const NFileReaderPtr& file, const NKeyMakerPtr& keys, size_t index) const
{
    const N7zCoder& coder = this->coders[index];
    if(coder.method == METHOD_BCJ2)
    {
        if(coder.inputCount != BCJ2_INPUT_COUNT)
        {
            ThrowDamaged();
        }
        NSourcePtr main = OpenInput(file, keys, coder.firstInput);
        NSourcePtr calls = OpenInput(file, keys, coder.firstInput + 1U);
        NSourcePtr jumps = OpenInput(file, keys, coder.firstInput + 2U);
        NSourcePtr range = OpenInput(file, keys, coder.firstInput + 3U);
        return std::make_unique<NBcj2Decoder>(std::move(main), std::move(calls), std::move(jumps), std::move(range));
    }
    if(coder.inputCount != 1)
    {
        ThrowUnsupported(QStringLiteral("7z %1").arg(coder.method, 0, 16));
    }

    if(!this->inputCoders[coder.firstInput])
    {
        // Data that comes straight from the file can be unpacked on several threads.
        const N7zPackedStream& stream = this->packedStreams[this->inputStreams[coder.firstInput]];
        const NPackedRange range{ stream.offset, stream.size };
        NSourcePtr splitSource;
        switch(coder.method)
        {
        case METHOD_LZMA2:
            splitSource = NStreamSplitter::OpenLzma2(file, range, GetDictionarySize(coder));
            break;
        case METHOD_BZIP2:
            splitSource = NStreamSplitter::Open(NPackerKind::BZIP2, file, range);
            break;
        case METHOD_ZSTD:
            splitSource = NStreamSplitter::Open(NPackerKind::ZSTD, file, range);
            break;
        default:
            break;
        }
        if(splitSource)
        {
            return splitSource;
        }
    }

    NSourcePtr input = OpenInput(file, keys, coder.firstInput);
    const std::optional<NBranchKind> branchKind = GetBranchKind(coder.method);
    NSourcePtr source;
    if(coder.method == METHOD_COPY)
    {
        source = std::move(input);
    }
    else if(coder.method == METHOD_AES)
    {
        source = OpenAes(coder, std::move(input), file->GetPassword(), *keys);
    }
    else if(coder.method == METHOD_DELTA)
    {
        CheckProps(coder, 1);
        source = std::make_unique<NDeltaDecoder>(std::move(input), static_cast<quint8>(coder.props.at(0)) + 1U);
    }
    else if(branchKind)
    {
        const quint32 startOffset = coder.props.size() >= 4 ? qFromLittleEndian<quint32>(coder.props.constData()) : 0;
        source = std::make_unique<NBranchDecoder>(std::move(input), *branchKind, startOffset);
    }
    else if(coder.method == METHOD_LZMA)
    {
        const quint32 dictionarySize = GetDictionarySize(coder);
        const NLzmaProps props = NLzmaProps::FromByte(static_cast<quint8>(coder.props.at(0)));
        source = std::make_unique<NLzmaDecoder>(MakeInput(std::move(input)), props, dictionarySize, coder.size);
    }
    else if(coder.method == METHOD_LZMA2)
    {
        source = std::make_unique<NLzma2Decoder>(MakeInput(std::move(input)), GetDictionarySize(coder));
    }
    else if(coder.method == METHOD_PPMD)
    {
        CheckProps(coder, PPMD_PROPS_SIZE);
        const quint32 order = static_cast<quint8>(coder.props.at(0));
        const quint32 memorySize = qFromLittleEndian<quint32>(coder.props.constData() + 1);
        source = std::make_unique<NPpmd7Decoder>(MakeInput(std::move(input)), order, memorySize, coder.size);
    }
    else if(coder.method == METHOD_DEFLATE || coder.method == METHOD_DEFLATE64)
    {
        source = std::make_unique<NInflateDecoder>(MakeInput(std::move(input)), coder.method == METHOD_DEFLATE64 ? NInflateKind::DEFLATE64 : NInflateKind::DEFLATE);
    }
    else if(coder.method == METHOD_BZIP2)
    {
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(input)));
    }
    else if(coder.method == METHOD_ZSTD)
    {
        source = std::make_unique<NZstdDecoder>(MakeInput(std::move(input)));
    }
    else if(coder.method == METHOD_LZ4)
    {
        source = std::make_unique<NLz4Decoder>(MakeInput(std::move(input)));
    }
    else
    {
        ThrowUnsupported(QStringLiteral("7z %1").arg(coder.method, 0, 16));
    }
    return source;
}

}
