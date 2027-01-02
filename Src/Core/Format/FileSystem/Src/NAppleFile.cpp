#include "NAppleFile.h"

#include "NArchiveError.h"
#include "NBlockSource.h"
#include "NByteParser.h"
#include "NInflateDecoder.h"
#include "NLzBitmapBlock.h"
#include "NLzfseBlock.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 16;
constexpr quint64 BLOCK_SIZE = 65536;

enum class NMethod
{
    STORED,
    ZLIB,
    LZVN,
    LZFSE,
    LZ_BITMAP
};

struct NKind
{
    quint32 number;
    NMethod method;
    bool isInResource;
};

constexpr std::array<NKind, 10> KINDS{ {
    { 3, NMethod::ZLIB, false },
    { 4, NMethod::ZLIB, true },
    { 7, NMethod::LZVN, false },
    { 8, NMethod::LZVN, true },
    { 9, NMethod::STORED, false },
    { 10, NMethod::STORED, true },
    { 11, NMethod::LZFSE, false },
    { 12, NMethod::LZFSE, true },
    { 13, NMethod::LZ_BITMAP, false },
    { 14, NMethod::LZ_BITMAP, true },
} };

NBlockSource::NBlock Unpack(NMethod method, const QByteArray& packed, quint64 size)
{
    constexpr quint8 STORED_LZVN = 0x06;
    constexpr quint8 STORED_MASK = 0x0F;
    NBlockSource::NBlock block(static_cast<size_t>(size));
    const std::span<const quint8> data(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    if(data.empty())
    {
        ThrowDamaged();
    }
    // Data that does not get smaller is stored after a byte that cannot start packed data.
    const bool isStored = method == NMethod::STORED || (method == NMethod::LZVN ? data[0] == STORED_LZVN : (data[0] & STORED_MASK) == STORED_MASK);
    if(isStored)
    {
        if(data.size() - 1 < block.size())
        {
            ThrowDamaged();
        }
        std::ranges::copy(data.subspan(1, block.size()), block.begin());
    }
    else if(method == NMethod::ZLIB)
    {
        constexpr qsizetype ZLIB_HEADER_SIZE = 2;
        NInflateDecoder(MakeInput(std::make_unique<NMemorySource>(packed.mid(ZLIB_HEADER_SIZE)))).ReadExact(block.data(), block.size());
    }
    else if(method == NMethod::LZVN)
    {
        NLzfseBlock::UnpackLzvn(data, block);
    }
    else if(method == NMethod::LZ_BITMAP)
    {
        NLzBitmapBlock::Unpack(data, block);
    }
    else
    {
        NLzfseBlock::Unpack(data, block);
    }
    return block;
}

// The places of the blocks in the resource fork: zlib has a normal resource fork around them, the others only a table.
std::vector<NExtent> ReadTable(const NFileReader& resource, NMethod method, quint64 blockCount)
{
    std::vector<NExtent> blocks;
    if(method == NMethod::ZLIB)
    {
        const quint64 dataOffset = NByteParser(resource.ReadBlock(0, sizeof(quint32))).ReadBe32() + sizeof(quint32);
        const quint32 count = NByteParser(resource.ReadBlock(dataOffset, sizeof(quint32))).ReadLe32();
        if(count < blockCount)
        {
            ThrowDamaged();
        }
        NByteParser table(resource.ReadBlock(dataOffset + sizeof(quint32), blockCount * 2 * sizeof(quint32)));
        while(table.GetLeft() > 0)
        {
            const quint64 offset = dataOffset + table.ReadLe32();
            blocks.push_back({ offset, table.ReadLe32() });
        }
    }
    else
    {
        NByteParser table(resource.ReadBlock(0, (blockCount + 1) * sizeof(quint32)));
        quint64 offset = table.ReadLe32();
        while(table.GetLeft() > 0)
        {
            const quint64 end = table.ReadLe32();
            if(end < offset)
            {
                ThrowDamaged();
            }
            blocks.push_back({ offset, end - offset });
            offset = end;
        }
    }
    return blocks;
}

}

quint64 NAppleFile::GetSize(const QByteArray& attribute)
{
    NByteParser parser(attribute);
    parser.Skip(2 * sizeof(quint32));
    const quint64 size = parser.ReadLe64();
    if(size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
    {
        ThrowDamaged();
    }
    return size;
}

NSourcePtr NAppleFile::Open(const QByteArray& attribute, const NFileReaderPtr& resource)
{
    const quint64 size = GetSize(attribute);
    NByteParser parser(attribute);
    parser.Skip(sizeof(quint32));
    const auto kind = std::ranges::find(KINDS, parser.ReadLe32(), &NKind::number);
    if(kind == KINDS.end())
    {
        ThrowUnsupported(QStringLiteral("decmpfs"));
    }
    NSourcePtr source;
    if(kind->isInResource)
    {
        if(!resource)
        {
            ThrowDamaged();
        }
        const quint64 blockCount = (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
        source = std::make_unique<NBlockSource>(blockCount, BLOCK_SIZE, [resource, size, method = kind->method, blocks = ReadTable(*resource, kind->method, blockCount)](quint64 index)
                                                {
                                                    const NExtent& place = blocks[static_cast<size_t>(index)];
                                                    if(place.size > 2 * BLOCK_SIZE)
                                                    {
                                                        ThrowDamaged();
                                                    }
                                                    const NBlockSource::NBlock block = Unpack(method, resource->ReadBlock(place.offset, place.size), std::min(BLOCK_SIZE, size - index * BLOCK_SIZE));
                                                    return block;
                                                });
    }
    else
    {
        if(size > BLOCK_SIZE)
        {
            ThrowDamaged();
        }
        const NBlockSource::NBlock block = size == 0 ? NBlockSource::NBlock() : Unpack(kind->method, attribute.mid(HEADER_SIZE), size);
        source = std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(block.data()), static_cast<qsizetype>(block.size())));
    }
    return source;
}

}
