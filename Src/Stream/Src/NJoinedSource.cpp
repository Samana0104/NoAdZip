#include "NJoinedSource.h"

#include "NBlockSource.h"
#include "NEntrySource.h"

namespace NoAdZip
{

struct NJoinedSource::NOpenPart
{
    explicit NOpenPart(const NStreamPart& part)
        : source(part.open())
        , data(*this->source, part.size, part.crc)
    {
    }

    NSourcePtr source;
    NEntrySource data;
};

NJoinedSource::NJoinedSource(std::vector<NStreamPart> parts)
    : parts(std::move(parts))
{
}

NJoinedSource::~NJoinedSource() = default;

NSourcePtr NJoinedSource::OpenParallel(std::vector<NStreamPart> parts)
{
    constexpr quint64 MAX_PART_SIZE = 64 * 1024 * 1024;
    const quint64 maxSize = parts.empty() ? 0 : std::ranges::max_element(parts, {}, &NStreamPart::size)->size;
    const quint64 count = parts.size();
    NSourcePtr source;
    if(count < 2 || maxSize > MAX_PART_SIZE)
    {
        source = std::make_unique<NJoinedSource>(std::move(parts));
    }
    else
    {
        source = std::make_unique<NBlockSource>(count, maxSize, [parts = std::move(parts)](quint64 index)
                                                {
                                                    const NStreamPart& part = parts[index];
                                                    NOpenPart open(part);
                                                    NBlockSource::NBlock data(static_cast<size_t>(part.size));
                                                    open.data.ReadExact(data.data(), data.size());
                                                    quint8 extra = 0;
                                                    static_cast<void>(open.data.Read(&extra, 1)); // checks the CRC-32
                                                    return data;
                                                });
    }
    return source;
}

size_t NJoinedSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && this->index < this->parts.size())
    {
        if(!this->current)
        {
            this->current = std::make_unique<NOpenPart>(this->parts[this->index]);
        }
        count = this->current->data.Read(out, size);
        if(count == 0)
        {
            this->current.reset();
            this->index++;
        }
    }
    return count;
}

}
