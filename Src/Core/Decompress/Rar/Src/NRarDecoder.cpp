#include "NRarDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NRarDecoder::NRarDecoder(quint64 historySize, size_t maxStep)
    : NWindowDecoder(historySize, maxStep)
{
}

void NRarDecoder::StartFile(NInputPtr newInput, quint64 packedSize, std::optional<quint64> size)
{
    this->input = std::move(newInput);
    this->bits.emplace(*this->input);
    this->packedBits = packedSize * 8;
    this->fileSize = size;
    this->filePos = 0;
    this->filters.clear();
    this->isFileStarted = false;
    this->isFinished = false;
}

void NRarDecoder::FinishFile()
{
    if(this->isFileStarted)
    {
        OnFileEnd();
    }
}

void NRarDecoder::Decode()
{
    this->startPos = this->writePos;
    if(!this->isFileStarted)
    {
        OnFileStart();
        this->isFileStarted = true;
    }
    const quint64 left = this->fileSize ? *this->fileSize - this->filePos : std::numeric_limits<quint64>::max();
    const size_t room = this->writeLimit - this->writePos;
    const size_t stopPos = this->writePos + static_cast<size_t>(std::min<quint64>(left, room));
    DecodeUntil(stopPos);

    const size_t count = this->writePos - this->startPos;
    if(count >= left)
    {
        this->writePos = this->startPos + static_cast<size_t>(left);
        this->isFinished = true;
    }
    else if(this->writePos < stopPos)
    {
        if(this->fileSize)
        {
            ThrowDamaged();
        }
        this->isFinished = true;
    }
    this->filePos += this->writePos - this->startPos;
}

void NRarDecoder::AddFilter(NRarFilter filter)
{
    constexpr size_t MAX_FILTER_COUNT = 8192;
    if(this->filters.size() >= MAX_FILTER_COUNT)
    {
        ThrowDamaged();
    }
    filter.start += this->filePos + (this->writePos - this->startPos);
    const auto place = std::ranges::upper_bound(this->filters, filter.start, {}, &NRarFilter::start);
    this->filters.insert(place, filter);
}

}
