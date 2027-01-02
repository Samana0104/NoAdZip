#include "NCipherView.h"

#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
constexpr size_t BLOCKS_AT_ONCE = 1024;

using NBlocks = std::vector<NBlockCipher::NBlock>;

void CheckPlace(const NFileReader& file, const NExtent& data)
{
    if(data.offset > file.GetSize() || data.size > file.GetSize() - data.offset)
    {
        ThrowDamaged();
    }
}

// The blocks that a request touches
struct NRange
{
    quint64 first = 0;
    size_t skipped = 0; // bytes in front of the request
    size_t size = 0;    // bytes of the request that are in the blocks
    size_t count = 0;

    NRange(quint64 offset, size_t wanted, quint64 dataSize)
        : first(offset / BLOCK_SIZE)
        , skipped(static_cast<size_t>(offset % BLOCK_SIZE))
    {
        const quint64 left = offset < dataSize ? dataSize - offset : 0;
        this->size = static_cast<size_t>(std::min({ quint64{ wanted }, left, quint64{ BLOCKS_AT_ONCE * BLOCK_SIZE - this->skipped } }));
        this->count = static_cast<size_t>((this->skipped + this->size + BLOCK_SIZE - 1) / BLOCK_SIZE);
    }
};

}

NFileReaderPtr NCipherView::OpenCounter(const NFileReaderPtr& file, const NExtent& data, const QByteArray& key, const NBlockCipher::NBlock& counter)
{
    CheckPlace(*file, data);
    const auto read = [file, data, aes = std::make_shared<const NAes>(key), counter](quint64 offset, quint8* out, size_t wanted)
    {
        const NRange range(offset, wanted, data.size);
        NBlocks keyStream(range.count);
        const quint64 high = qFromBigEndian<quint64>(counter.data());
        const quint64 low = qFromBigEndian<quint64>(counter.data() + sizeof(quint64));
        for(size_t index = 0; index < range.count; index++)
        {
            const quint64 newLow = low + range.first + index;
            qToBigEndian(high + (newLow < low ? 1 : 0), keyStream[index].data());
            qToBigEndian(newLow, keyStream[index].data() + sizeof(quint64));
        }
        aes->Encrypt(keyStream);
        const size_t size = file->ReadAt(data.offset + offset, out, range.size);
        const quint8* const mask = range.count > 0 ? keyStream.front().data() + range.skipped : nullptr;
        for(size_t index = 0; index < size; index++)
        {
            out[index] ^= mask[index];
        }
        return size;
    };
    NFileReaderPtr view = std::make_shared<NFileReader>(file, data.size, read);
    return view;
}

NFileReaderPtr NCipherView::OpenChain(const NFileReaderPtr& file, const NExtent& data, const QByteArray& key, const NBlockCipher::NBlock& start)
{
    CheckPlace(*file, data);
    const quint64 wholeSize = data.size / BLOCK_SIZE * BLOCK_SIZE;
    const auto read = [file, data, wholeSize, aes = std::make_shared<const NAes>(key), start](quint64 offset, quint8* out, size_t wanted)
    {
        const NRange range(offset, wanted, wholeSize);
        if(range.size == 0)
        {
            return size_t{ 0 };
        }
        NBlockCipher::NBlock previous = start;
        if(range.first > 0)
        {
            const QByteArray bytes = file->ReadBlock(data.offset + (range.first - 1) * BLOCK_SIZE, BLOCK_SIZE);
            std::ranges::copy(bytes, previous.begin());
        }
        NBlocks blocks(range.count);
        const size_t size = file->ReadAt(data.offset + range.first * BLOCK_SIZE, blocks.front().data(), range.count * BLOCK_SIZE);
        aes->DecryptChain(std::span(blocks).first(size / BLOCK_SIZE), previous);
        const size_t decrypted = size / BLOCK_SIZE * BLOCK_SIZE;
        const size_t count = std::min<size_t>(range.size, decrypted - std::min<size_t>(decrypted, range.skipped));
        std::memcpy(out, blocks.front().data() + range.skipped, count);
        return count;
    };
    NFileReaderPtr view = std::make_shared<NFileReader>(file, wholeSize, read);
    return view;
}

}
