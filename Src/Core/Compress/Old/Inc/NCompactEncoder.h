#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Both steps of Compact Pro: run lengths, and then matches with three Huffman codes for each block
class NCompactEncoder final : public NBlockEncoder
{
public:
    explicit NCompactEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;
    void Finish(NByteSink& sink) override;

    // Only the first step. Data that is not packed needs it too. last: the byte before the data, if there is one
    [[nodiscard]] static std::vector<quint8> EncodeRuns(std::span<const quint8> data, std::optional<quint8> last, bool isLast);

private:
    // A literal if distance is 0. Then length holds the byte.
    struct NToken
    {
        quint8 length = 0;
        quint16 distance = 0;
    };

    void WriteBlock(NByteSink& sink);

    NPackLevel level;
    std::vector<NToken> tokens; // of the block so far
    quint32 blockCost = 0;
};

}
