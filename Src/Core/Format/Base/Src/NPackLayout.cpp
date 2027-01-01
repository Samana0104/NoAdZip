#include "NPackLayout.h"

namespace NoAdZip
{

class NPackLayout::NSource final : public NByteSource
{
public:
    NSource(const std::vector<NPart>& parts, const NPackInput& input)
        : parts(parts)
        , input(input)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && size > 0 && this->index < this->parts.size())
        {
            const NPart& part = this->parts[this->index];
            count = static_cast<size_t>(std::min<quint64>(size, part.size - this->pos));
            if(count == 0)
            {
                this->index++;
                this->pos = 0;
                continue;
            }
            if(part.item)
            {
                if(this->pos == 0 && !part.isContinued)
                {
                    this->current = this->input.Open(*part.item);
                }
                this->current->ReadExact(out, count);
            }
            else if(part.data.isEmpty())
            {
                std::memset(out, 0, count);
            }
            else
            {
                std::memcpy(out, part.data.constData() + this->pos, count);
            }
            this->input.GetMonitor().Advance(part.item ? count : 0);
            this->pos += count;
        }
        return count;
    }

    // Jumps over whole blocks of zeros, and returns how many there were.
    [[nodiscard]] quint64 SkipZeros(size_t blockSize)
    {
        while(this->index < this->parts.size() && this->pos == this->parts[this->index].size)
        {
            this->index++;
            this->pos = 0;
        }
        const bool isZero = this->index < this->parts.size() && !this->parts[this->index].item && this->parts[this->index].data.isEmpty();
        const quint64 count = isZero ? (this->parts[this->index].size - this->pos) / blockSize : 0;
        this->pos += count * blockSize;
        return count;
    }

private:
    const std::vector<NPart>& parts;
    const NPackInput& input;
    size_t index = 0;
    quint64 pos = 0;    // in the part
    NSourcePtr current; // the newest file
};

void NPackLayout::ReadBlocks(const NPackInput& input, size_t blockSize, const NUseBlock& use) const
{
    std::vector<quint8> block(blockSize);
    NSource source(this->parts, input);
    bool isAtEnd = false;
    while(!isAtEnd)
    {
        const quint64 zeroCount = source.SkipZeros(blockSize);
        if(zeroCount > 0)
        {
            use({}, zeroCount);
        }
        const size_t count = source.ReadFully(block.data(), blockSize);
        std::fill(block.begin() + static_cast<ptrdiff_t>(count), block.end(), quint8{ 0 });
        isAtEnd = count < blockSize;
        const bool isZero = std::ranges::all_of(block, [](quint8 value)
                                                {
                                                    return value == 0;
                                                });
        if(count > 0)
        {
            use(isZero ? std::span<const quint8>() : std::span<const quint8>(block), 1);
        }
    }
}

void NPackLayout::AddData(const std::vector<quint8>& data)
{
    AddData(QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size())));
}

void NPackLayout::AddData(const QByteArray& data)
{
    if(!data.isEmpty())
    {
        this->parts.push_back({ std::nullopt, data, static_cast<quint64>(data.size()) });
        this->size += this->parts.back().size;
    }
}

void NPackLayout::AddFile(const NPackItem& item)
{
    const quint64 itemSize = NPackInput::GetSize(item);
    if(itemSize > 0)
    {
        this->parts.push_back({ item, {}, itemSize });
        this->size += itemSize;
    }
}

void NPackLayout::AddPart(const NPackItem& item, quint64 offset, quint64 partSize)
{
    if(partSize > 0)
    {
        this->parts.push_back({ item, {}, partSize, offset > 0 });
        this->size += partSize;
    }
}

void NPackLayout::AddLayout(const NPackLayout& layout)
{
    this->parts.insert(this->parts.end(), layout.parts.begin(), layout.parts.end());
    this->size += layout.size;
}

void NPackLayout::AddZeros(quint64 count)
{
    if(count > 0)
    {
        this->parts.push_back({ std::nullopt, {}, count });
        this->size += count;
    }
}

void NPackLayout::Align(quint64 alignment)
{
    AddZeros((alignment - this->size % alignment) % alignment);
}

quint64 NPackLayout::GetSize() const
{
    return this->size;
}

NSourcePtr NPackLayout::Open(const NPackInput& input) const
{
    NSourcePtr source = std::make_unique<NSource>(this->parts, input);
    return source;
}

void NPackLayout::Write(const NPackInput& input, NByteSink& sink) const
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    const NSourcePtr source = Open(input);
    size_t count = source->ReadFully(buffer.data(), buffer.size());
    while(count > 0)
    {
        sink.Write(buffer.data(), count);
        count = source->ReadFully(buffer.data(), buffer.size());
    }
}

}
