#include "NRarFilterSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NRarFilterSource::NRarFilterSource(NRarDecoder& decoder)
    : decoder(decoder)
{
}

size_t NRarFilterSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0)
    {
        if(this->blockPos < this->block.size())
        {
            count = std::min(size, this->block.size() - this->blockPos);
            std::memcpy(out, this->block.data() + this->blockPos, count);
            this->blockPos += count;
            break;
        }

        // The decoder knows a filter before it writes the first byte that the filter changes.
        count = this->decoder.Read(out, size);
        if(count == 0)
        {
            break;
        }
        const quint64 end = this->position + count;
        if(!this->decoder.filters.empty() && this->decoder.filters.front().start < end)
        {
            const quint64 start = std::max(this->decoder.filters.front().start, this->position);
            const size_t plainSize = static_cast<size_t>(start - this->position);
            this->block.assign(out + plainSize, out + count);
            this->blockPos = 0;
            this->position = start;
            ReadFiltered();
            count = plainSize;
        }
        else
        {
            this->position = end;
        }
    }
    return count;
}

void NRarFilterSource::ReadFiltered()
{
    // On entry the block holds the bytes read so far, from this->position on. More than one filter can change them.
    std::deque<NRarFilter>& filters = this->decoder.filters;
    const std::vector<quint8> input = std::move(this->block);
    std::vector<quint8> done;
    auto next = input.begin();
    const quint64 inputEnd = this->position + input.size();
    while(!filters.empty() && filters.front().start < inputEnd)
    {
        const NRarFilter filter = filters.front();
        filters.pop_front();
        if(filter.start < this->position)
        {
            ThrowDamaged(); // overlaps the one before
        }
        const auto start = next + static_cast<ptrdiff_t>(filter.start - this->position);
        done.insert(done.end(), next, start);
        const size_t have = std::min(static_cast<size_t>(input.end() - start), size_t{ filter.size });
        next = start + static_cast<ptrdiff_t>(have);
        std::vector<quint8> part(start, next);
        part.resize(filter.size);
        ReadPart(std::span(part).subspan(have));

        filter.Apply(part);
        // RAR 3 can use several filters for the same part.
        while(!filters.empty() && filters.front().start == filter.start && filters.front().size == filter.size)
        {
            filters.front().Apply(part);
            filters.pop_front();
        }
        this->position = filter.start + part.size();
        done.insert(done.end(), part.begin(), part.end());
    }
    done.insert(done.end(), next, input.end());
    this->position = std::max(this->position, inputEnd);
    this->block = std::move(done);
}

void NRarFilterSource::ReadPart(std::span<quint8> out)
{
    while(!out.empty())
    {
        const size_t count = this->decoder.Read(out.data(), out.size());
        if(count == 0)
        {
            ThrowDamaged();
        }
        out = out.subspan(count);
    }
}

}
