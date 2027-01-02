#pragma once

#include "NBlockEncoder.h"
#include "NLsbBitWriter.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// The usual method of StuffIt (13). Its Huffman codes are the same for the whole file.
class NStuffItEncoder final : public NBlockEncoder
{
public:
    explicit NStuffItEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;
    void Finish(NByteSink& sink) override;

private:
    static constexpr size_t SYMBOLS = 321; // bytes, match lengths, and the end
    static constexpr size_t OFFSET_SYMBOLS = 17;

    // A literal if distance is 0. Then length holds the byte.
    struct NToken
    {
        quint16 length = 0;
        quint16 distance = 0;
    };

    template <size_t SIZE>
    struct NCode
    {
        std::array<quint32, SIZE> counts{};
        std::array<quint8, SIZE> lengths{};
        std::array<quint32, SIZE> codes{};

        void Make();
    };

    // Chooses the codes from the tokens so far. hasMore: more will follow, so every symbol needs a code.
    void WriteHeader(bool hasMore);
    void WriteLengths(std::span<const quint8> lengths);
    void WriteTokens(NByteSink& sink);

    NPackLevel level;
    std::vector<NToken> tokens;                // that wait for the codes
    std::array<NCode<SYMBOLS>, 2> symbolCodes; // after bytes, and after matches
    NCode<OFFSET_SYMBOLS> offsetCode;
    NLsbBitWriter writer;
    bool hasHeader = false;
    bool isAfterMatch = false;
};

}
