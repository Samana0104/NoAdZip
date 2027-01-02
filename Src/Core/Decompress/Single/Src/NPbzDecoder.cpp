#include "NPbzDecoder.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NInflateDecoder.h"
#include "NLz4Decoder.h"
#include "NLzBitmapBlock.h"
#include "NLzfseDecoder.h"
#include "NMemorySource.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

namespace
{

constexpr char LZMA = 'x';
constexpr char LZFSE = 'e';
constexpr char ZLIB = 'z';
constexpr char LZ4 = '4';
constexpr char LZ_BITMAP = 'b';

// Frames of Apple around LZ4, which have the sizes of each block
std::vector<quint8> UnpackLz4(std::span<const quint8> packed, const size_t size)
{
    constexpr size_t HEADER_SIZE = 12;
    constexpr size_t STORED_HEADER_SIZE = 8;
    const auto hasMark = [&packed](const QByteArrayView mark)
    {
        return packed.size() >= sizeof(quint32) && QByteArrayView(packed.data(), sizeof(quint32)) == mark;
    };
    std::vector<quint8> out;
    if(!hasMark("bv41") && !hasMark("bv4-"))
    {
        out = NLz4Decoder::UnpackBlock(packed, size);
        return out;
    }
    while(!hasMark("bv4$"))
    {
        const bool isPacked = hasMark("bv41");
        const size_t headerSize = isPacked ? HEADER_SIZE : STORED_HEADER_SIZE;
        if(packed.size() < headerSize || (!isPacked && !hasMark("bv4-")))
        {
            ThrowDamaged();
        }
        const size_t plainSize = qFromLittleEndian<quint32>(packed.data() + 4);
        const size_t packedSize = isPacked ? qFromLittleEndian<quint32>(packed.data() + 8) : plainSize;
        packed = packed.subspan(headerSize);
        if(packedSize > packed.size() || plainSize > size - out.size())
        {
            ThrowDamaged();
        }
        const std::span<const quint8> data = packed.first(packedSize);
        const std::vector<quint8> block = isPacked ? NLz4Decoder::UnpackBlock(data, plainSize) : std::vector<quint8>(data.begin(), data.end());
        out.insert(out.end(), block.begin(), block.end());
        packed = packed.subspan(packedSize);
    }
    return out;
}

// Reads a block whose size can be wrong, so the buffer grows with the data.
QByteArray Load(NInputBuffer& input, quint64 size)
{
    constexpr quint64 STEP = 1024 * 1024;
    QByteArray data;
    while(size > 0)
    {
        const quint64 count = std::min(size, STEP);
        data += input.ReadBytes(static_cast<size_t>(count));
        size -= count;
    }
    return data;
}

}

NPbzDecoder::NPbzDecoder(NInputPtr input)
    : input(std::move(input))
{
    const QByteArray head = this->input->ReadBytes(HEADER_SIZE);
    if(!IsMatch(head))
    {
        ThrowDamaged();
    }
    this->method = head[3];
}

bool NPbzDecoder::IsMatch(const QByteArray& head)
{
    constexpr quint64 MAX_CHUNK = 1ULL << 32;
    const bool isMatch = head.size() >= static_cast<qsizetype>(HEADER_SIZE) && head.startsWith("pbz") && qFromBigEndian<quint64>(head.constData() + 4) <= MAX_CHUNK;
    return isMatch;
}

NSourcePtr NPbzDecoder::OpenChunk(const char method, NSourcePtr source, const quint64 packedSize, const quint64 size)
{
    constexpr quint64 MAX_RATIO = 256;
    constexpr quint8 ZLIB_MARK = 0x78;
    if(packedSize == size)
    {
        return source; // data that does not get smaller
    }
    NSourcePtr plain;
    switch(method)
    {
    case LZMA:
        plain = NStreamPacker::Open(NPackerKind::XZ, std::move(source));
        break;
    case LZFSE:
        plain = std::make_unique<NLzfseDecoder>(MakeInput(std::move(source)));
        break;
    case ZLIB:
    {
        const NInputPtr data = MakeInput(std::move(source));
        data->Fill();
        if(*data->pos == ZLIB_MARK) // Normal Deflate never starts like this.
        {
            data->Skip(sizeof(quint16));
        }
        plain = std::make_unique<NInflateDecoder>(data);
        break;
    }
    case LZ4:
    case LZ_BITMAP:
    {
        if(size / MAX_RATIO > packedSize)
        {
            ThrowDamaged();
        }
        const QByteArray bytes = Load(*MakeInput(std::move(source)), packedSize);
        const std::span<const quint8> packed(reinterpret_cast<const quint8*>(bytes.constData()), static_cast<size_t>(bytes.size()));
        std::vector<quint8> data(method == LZ_BITMAP ? size : 0);
        if(method == LZ_BITMAP)
        {
            NLzBitmapBlock::Unpack(packed, data);
        }
        else
        {
            data = UnpackLz4(packed, size);
        }
        plain = std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size())));
        break;
    }
    default:
        ThrowUnsupported(QStringLiteral("pbz") + QLatin1Char(method));
    }
    return plain;
}

size_t NPbzDecoder::Read(quint8* out, const size_t size)
{
    while(this->chunkLeft == 0 && size > 0)
    {
        if(this->input->IsAtEnd())
        {
            return 0;
        }
        const auto readSize = [this]
        {
            const quint64 high = this->input->ReadBe32();
            return high << 32 | this->input->ReadBe32();
        };
        this->chunkLeft = readSize();
        const quint64 packedSize = readSize();
        this->chunk = OpenChunk(this->method, std::make_unique<NMemorySource>(Load(*this->input, packedSize)), packedSize, this->chunkLeft);
    }
    const size_t count = this->chunk ? this->chunk->Read(out, static_cast<size_t>(std::min<quint64>(size, this->chunkLeft))) : 0;
    if(count == 0 && size > 0)
    {
        ThrowDamaged();
    }
    this->chunkLeft -= count;
    return count;
}

}
