#include "NBlockImage.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_BLOCK_SIZE = 64ULL * 1024 * 1024;
constexpr quint64 MAX_KEPT_SIZE = 128ULL * 1024 * 1024;
constexpr size_t MAX_KEPT_BLOCKS = 256;

}

NBlockImage::NBlockImage(quint64 size, quint64 blockSize, NLoad load)
    : size(size)
    , blockSize(blockSize)
    , load(std::move(load))
{
    if(blockSize == 0)
    {
        ThrowDamaged();
    }
    if(blockSize > MAX_BLOCK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

NFileReaderPtr NBlockImage::Open(const NFileReaderPtr& container, quint64 size, quint64 blockSize, NLoad load)
{
    const auto image = std::make_shared<NBlockImage>(size, blockSize, std::move(load));
    NFileReaderPtr file = std::make_shared<NFileReader>(container, size, [image](quint64 offset, quint8* out, size_t wanted)
                                                        {
                                                            const size_t count = image->ReadAt(offset, out, wanted);
                                                            return count;
                                                        });
    return file;
}

size_t NBlockImage::ReadAt(quint64 offset, quint8* out, size_t wanted)
{
    const size_t total = static_cast<size_t>(std::min<quint64>(wanted, this->size - std::min(offset, this->size)));
    size_t done = 0;
    while(done < total)
    {
        const quint64 position = offset + done;
        const quint64 inside = position % this->blockSize;
        const NBlockPtr block = GetBlock(position / this->blockSize);
        const size_t count = static_cast<size_t>(std::min<quint64>(total - done, this->blockSize - inside));
        if(inside + count > block->size())
        {
            ThrowDamaged();
        }
        std::memcpy(out + done, block->data() + inside, count);
        done += count;
    }
    return total;
}

NBlockImage::NBlockPtr NBlockImage::GetBlock(quint64 index)
{
    {
        const std::scoped_lock lock(this->keptMutex);
        const auto found = std::ranges::find(this->kept, index, &std::pair<quint64, NBlockPtr>::first);
        if(found != this->kept.end())
        {
            const auto item = *found;
            this->kept.erase(found);
            this->kept.push_front(item);
            return item.second;
        }
    }
    // Two threads can unpack the same block at once. That is rare, and does no harm.
    const NBlockPtr block = std::make_shared<const NBlock>(this->load(index));
    {
        const std::scoped_lock lock(this->keptMutex);
        this->kept.emplace_front(index, block);
        const size_t maxCount = static_cast<size_t>(std::clamp<quint64>(MAX_KEPT_SIZE / this->blockSize, 1, MAX_KEPT_BLOCKS));
        while(this->kept.size() > maxCount)
        {
            this->kept.pop_back();
        }
    }
    return block;
}

}
