#pragma once

#include "NInputBuffer.h"
#include "NLzmaModel.h"
#include "NRangeDecoder.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// LZMA data without a header
class NLzmaDecoder : public NWindowDecoder
{
public:
    // Without a size, the data ends with an end marker.
    NLzmaDecoder(NInputPtr input, const NLzmaProps& props, quint32 dictionarySize, std::optional<quint64> size);

    static constexpr quint32 MIN_DICTIONARY_SIZE = 4096;

protected:
    // For LZMA2, which sets the properties later
    NLzmaDecoder(NInputPtr input, quint32 dictionarySize);

    void Decode() override;

    void SetProps(const NLzmaProps& props); // also resets the state
    void ResetState();
    void ResetPosition(); // the dictionary starts at the current position
    void StartRange();
    // Decodes until writePos >= limit. Returns false at the end marker.
    bool DecodeUntil(size_t limit);

    NInputPtr input;
    NRangeDecoder range;
    size_t dictionaryStart = 0; // the byte before this position does not count

private:
    [[gnu::always_inline]] static inline quint32 DecodeLength(NRangeDecoder& rc, NLzmaModel::NLengthProbs& probs, size_t posState);

    NLzmaProps props;
    NLzmaModel model;
    std::array<quint32, NLzmaModel::REP_COUNT> reps{}; // the last distances, minus 1
    quint32 state = 0;
    size_t positionBase = 0; // where the dictionary starts in the window, used only for the lowest bits
    std::optional<quint64> leftSize;
    bool isStarted = false;
};

}
