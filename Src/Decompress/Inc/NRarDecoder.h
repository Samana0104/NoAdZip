#pragma once

#include "NInputBuffer.h"
#include "NMsbBitReader.h"
#include "NRarFilter.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// Base of the decoders for the RAR versions.
//
// In a solid archive the files share one window, but each has its own packed data. So a decoder is told about each file,
// and its output is the data of all of them without a gap. The filters are not applied yet.
class NRarDecoder : public NWindowDecoder
{
public:
    // Call this when all output of the file before has been read. packedSize is needed to find the end of the data.
    // Without a size, the file ends where the packed data ends.
    void StartFile(NInputPtr newInput, quint64 packedSize, std::optional<quint64> size);

    // Call this after the output of a file, if another file follows. In solid archives there can be tables for it.
    void FinishFile();

    // The filters found so far for the current file, in the order of their start
    std::deque<NRarFilter> filters;

protected:
    NRarDecoder(quint64 historySize, size_t maxStep);

    void Decode() final;

    // Reads what comes before the first symbol. Called for each file.
    virtual void OnFileStart() = 0;
    // Decodes until writePos >= stopPos or the packed data ends.
    virtual void DecodeUntil(size_t stopPos) = 0;
    // Reads what is left after the last byte of the file.
    virtual void OnFileEnd() = 0;

    // filter.start counts from the current position.
    void AddFilter(NRarFilter filter);
    // True when all bits of the packed data are used up.
    [[nodiscard]] inline bool IsDataEnd() const
    {
        return this->bits->GetBitOffset() >= this->packedBits;
    }

    NInputPtr input;
    std::optional<NMsbBitReader> bits;

private:
    quint64 packedBits = 0;
    std::optional<quint64> fileSize;
    quint64 filePos = 0; // when Decode was called
    size_t startPos = 0; // writePos when Decode was called
    bool isFileStarted = false;
};

}
