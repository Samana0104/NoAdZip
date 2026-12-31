#pragma once

#include "NInputBuffer.h"
#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

enum class NInflateKind
{
    DEFLATE,
    DEFLATE64,
    NSIS // Deflate, but the size of a stored block comes without its inverted copy
};

// Deflate (RFC 1951) and its variants
class NInflateDecoder final : public NWindowDecoder
{
public:
    explicit NInflateDecoder(NInputPtr input, NInflateKind kind = NInflateKind::DEFLATE);

    // Starts the next Deflate stream in the same input. Matches can reach into the previous output (MSZIP needs this).
    void Restart();

protected:
    void Decode() override;

private:
    static constexpr size_t MAX_LITERAL_SYMBOLS = 288;
    static constexpr size_t MAX_DISTANCE_SYMBOLS = 32;
    static constexpr size_t LITERAL_TABLE_SIZE = 2048 + 1024;
    static constexpr size_t DISTANCE_TABLE_SIZE = 256 + 1024;

    enum class NBlockState
    {
        HEADER,
        STORED,
        CODED
    };

    void ReadBlockHeader();
    void ReadDynamicCodes();
    void UseFixedCodes();
    void CopyStored();
    void DecodeSymbols();

    NInputPtr input;
    NLsbBitReader bits;
    NInflateKind kind;
    bool isDeflate64 = false;
    bool isLastBlock = false;
    NBlockState blockState = NBlockState::HEADER;
    size_t storedSize = 0;
    std::array<quint32, LITERAL_TABLE_SIZE> literalTable{};
    std::array<quint32, DISTANCE_TABLE_SIZE> distanceTable{};
};

}
