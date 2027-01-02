#include "NArsenicDecoder.h"

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NStuffItTables.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned CODE_BITS = 26;
constexpr quint32 FULL_RANGE = 1U << (CODE_BITS - 1);
constexpr quint32 HALF_RANGE = 1U << (CODE_BITS - 2);
constexpr quint32 LIMIT = 1024;

}

NArsenicDecoder::NModel::NModel(const quint32 first, const size_t count, const quint32 step, const quint32 limit)
    : first(first)
    , step(step)
    , limit(limit)
    , counts(count)
{
    Reset();
}

void NArsenicDecoder::NModel::Reset()
{
    std::ranges::fill(this->counts, this->step);
    this->total = this->step * static_cast<quint32>(this->counts.size());
}

NArsenicDecoder::NArsenicDecoder(NInputPtr input)
    : input(std::move(input))
    , bits(*this->input)
    , range(FULL_RANGE)
    , bitModel(0, 2, 1, 256)
    , kindModel(0, 11, 8, LIMIT)
{
    constexpr unsigned MIN_BLOCK_BITS = 9;
    // Each model is for places in the list of bytes: 2 to 3, 4 to 7, and so on.
    constexpr std::array<quint32, 7> STEPS{ 8, 4, 4, 4, 2, 2, 1 };
    for(size_t index = 0; index < STEPS.size(); index++)
    {
        const quint32 first = 2U << index;
        this->placeModels.emplace_back(first, first, STEPS[index], LIMIT);
    }
    this->code = this->bits.Read(CODE_BITS);
    const quint32 mark = ReadBits(8);
    if(mark != 'A' || ReadBits(8) != 's')
    {
        ThrowDamaged();
    }
    this->blockBits = ReadBits(4) + MIN_BLOCK_BITS;
    this->isLast = ReadSymbol(this->bitModel) != 0;
}

quint32 NArsenicDecoder::ReadSymbol(NModel& model)
{
    const quint32 unit = this->range / model.total;
    const quint32 target = std::min(this->code / unit, model.total - 1);
    size_t symbol = 0;
    quint32 before = 0;
    while(before + model.counts[symbol] <= target)
    {
        before += model.counts[symbol];
        symbol++;
    }
    this->code -= unit * before;
    const bool isTop = before + model.counts[symbol] == model.total;
    this->range = isTop ? this->range - unit * before : unit * model.counts[symbol];
    if(this->range <= HALF_RANGE)
    {
        const unsigned shift = static_cast<unsigned>(std::bit_width(HALF_RANGE) - std::bit_width(this->range)) + (std::has_single_bit(this->range) ? 1 : 0);
        this->range <<= shift;
        this->code = this->code << shift | this->bits.Read(shift);
    }

    model.counts[symbol] += model.step;
    model.total += model.step;
    if(model.total > model.limit)
    {
        model.total = 0;
        for(quint32& count : model.counts)
        {
            count = (count + 1) / 2;
            model.total += count;
        }
    }
    return model.first + static_cast<quint32>(symbol);
}

quint32 NArsenicDecoder::ReadBits(const unsigned count)
{
    quint32 value = 0;
    for(unsigned index = 0; index < count; index++)
    {
        value |= ReadSymbol(this->bitModel) << index;
    }
    return value;
}

void NArsenicDecoder::FillBlock(const size_t count, const quint8 byte)
{
    if(count > (size_t{ 1 } << this->blockBits) - this->block.size())
    {
        ThrowDamaged();
    }
    this->block.insert(this->block.end(), count, byte);
}

void NArsenicDecoder::ReadBlock()
{
    constexpr quint32 LAST_RUN_KIND = 1;
    constexpr quint32 SECOND_PLACE = 2;
    constexpr quint32 FIRST_MODEL = 3;
    constexpr quint32 END = 10;
    constexpr size_t CHECK_INTERVAL = 4096;
    this->isRandom = ReadSymbol(this->bitModel) != 0;
    this->place = ReadBits(this->blockBits);
    std::array<quint8, 256> recent;
    std::iota(recent.begin(), recent.end(), quint8{ 0 });
    this->block.clear();
    size_t nextCheck = 0;
    for(quint32 kind = ReadSymbol(this->kindModel); kind != END;)
    {
        if(this->block.size() >= nextCheck)
        {
            this->bits.CheckEnd(); // Otherwise zeros after the end could go on for long.
            nextCheck = this->block.size() + CHECK_INTERVAL;
        }
        if(kind <= LAST_RUN_KIND)
        {
            // A number with the digits 1 and 2 says how often the last byte comes again.
            size_t count = 0;
            for(size_t weight = 1; kind <= LAST_RUN_KIND; weight *= 2)
            {
                if(weight > size_t{ 1 } << this->blockBits)
                {
                    ThrowDamaged();
                }
                count += weight * (kind + 1);
                kind = ReadSymbol(this->kindModel);
            }
            FillBlock(count, recent.front());
            continue;
        }
        const quint32 index = kind == SECOND_PLACE ? 1 : ReadSymbol(this->placeModels[kind - FIRST_MODEL]);
        std::rotate(recent.begin(), recent.begin() + index, recent.begin() + index + 1);
        FillBlock(1, recent.front());
        kind = ReadSymbol(this->kindModel);
    }
    this->kindModel.Reset();
    for(NModel& model : this->placeModels)
    {
        model.Reset();
    }
    this->bits.CheckEnd();

    std::array<quint32, 256> starts{};
    for(const quint8 byte : this->block)
    {
        starts[byte]++;
    }
    quint32 sum = 0;
    for(quint32& start : starts)
    {
        const quint32 count = start;
        start = sum;
        sum += count;
    }
    this->order.resize(this->block.size());
    for(size_t index = 0; index < this->block.size(); index++)
    {
        quint32& start = starts[this->block[index]];
        this->order[start] = static_cast<quint32>(index);
        start++;
    }
    if(!this->block.empty() && this->place >= this->block.size())
    {
        ThrowDamaged();
    }
    this->left = this->block.size();
    this->gap = 0;
    this->gapLeft = NStuffItTables::GetRandomGaps().front();
    this->equalCount = 0;
    this->lastByte = 0;
}

quint8 NArsenicDecoder::TakeByte()
{
    this->place = this->order[this->place];
    quint8 byte = this->block[this->place];
    if(this->isRandom)
    {
        if(this->gapLeft == 0)
        {
            byte ^= 1;
            this->gap = (this->gap + 1) % NStuffItTables::RANDOM_COUNT;
            this->gapLeft = NStuffItTables::GetRandomGaps()[this->gap];
        }
        this->gapLeft--;
    }
    this->left--;
    return byte;
}

size_t NArsenicDecoder::Read(quint8* out, const size_t size)
{
    constexpr int RUN_START = 4;
    size_t count = 0;
    while(count < size)
    {
        if(this->repeat > 0)
        {
            const size_t part = std::min<size_t>(this->repeat, size - count);
            std::memset(out + count, this->lastByte, part);
            this->repeat -= static_cast<unsigned>(part);
            count += part;
            continue;
        }
        if(this->left == 0)
        {
            if(this->isLast)
            {
                break;
            }
            ReadBlock();
            this->isLast = ReadSymbol(this->bitModel) != 0;
            continue;
        }
        const quint8 byte = TakeByte();
        if(this->equalCount == RUN_START)
        {
            this->equalCount = 0;
            this->repeat = byte;
            continue;
        }
        this->equalCount = byte == this->lastByte ? this->equalCount + 1 : 1;
        this->lastByte = byte;
        out[count] = byte;
        count++;
    }
    this->crc = NCrc32::Update(this->crc, out, count);
    if(count < size && size > 0 && !this->isChecked)
    {
        this->isChecked = true;
        if(ReadBits(32) != this->crc)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    return count;
}

}
