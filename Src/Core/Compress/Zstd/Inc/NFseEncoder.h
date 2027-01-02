#pragma once

#include "NLsbBitWriter.h"

namespace NoAdZip
{

// The encoding table of a finite state entropy code (FSE, an ANS code), as used by Zstandard
class NFseEncoder final
{
public:
    static constexpr unsigned MAX_BITS = 9;
    static constexpr unsigned MIN_BITS = 5;
    static constexpr size_t MAX_SYMBOLS = 256;
    using NShares = std::array<qint16, MAX_SYMBOLS>; // how many states each symbol gets. -1: less than one.

    // Shares out 2^bits states by how often the symbols appear. At least two symbols must appear.
    [[nodiscard]] static NShares MakeShares(std::span<const quint32> counts, quint32 total, unsigned bits);
    // The best table size for this many symbols
    [[nodiscard]] static unsigned ChooseBits(std::span<const quint32> counts, quint32 total, unsigned maxBits);
    // The description of the table for the decoder
    static void WriteShares(const NShares& shares, unsigned bits, std::vector<quint8>& out);

    void Build(const NShares& shares, size_t symbolCount, unsigned bits);
    // For a table with only one symbol, which needs no bits at all
    void BuildSingle(quint8 symbol);

    [[nodiscard]] bool IsValid() const
    {
        return this->isValid;
    }

    // How many bits these symbols need. Infinite if the table does not have all of them.
    [[nodiscard]] double GetCost(std::span<const quint32> counts) const;

    // Symbols are encoded from the last to the first. The last one sets the state without writing bits.
    [[nodiscard]] quint32 Start(quint8 symbol) const
    {
        const NSymbol& item = this->symbols[symbol];
        const quint32 bitCount = (item.bitOffset + (1U << 15)) >> 16;
        const quint32 value = (bitCount << 16) - item.bitOffset;
        return this->states[(value >> bitCount) + static_cast<quint32>(item.stateOffset)];
    }

    template <typename TWriter>
    [[gnu::always_inline]] inline void Encode(TWriter& writer, quint32& state, quint8 symbol) const
    {
        const NSymbol& item = this->symbols[symbol];
        const quint32 bitCount = (state + item.bitOffset) >> 16;
        writer.Write(state & ((1U << bitCount) - 1), bitCount);
        state = this->states[(state >> bitCount) + static_cast<quint32>(item.stateOffset)];
    }

    // Writes the state, which the decoder reads first.
    template <typename TWriter>
    void Finish(TWriter& writer, quint32 state) const
    {
        writer.Write(state & ((1U << this->bits) - 1), this->bits);
    }

private:
    struct NSymbol
    {
        quint32 bitOffset;  // state + bitOffset has the number of bits in its high half
        qint32 stateOffset; // where the states of the symbol are
    };

    unsigned bits = 0;
    size_t symbolCount = 0;
    bool isValid = false;
    NShares shares{};
    std::array<quint16, size_t{ 1 } << MAX_BITS> states{};
    std::array<NSymbol, MAX_SYMBOLS> symbols{};
};

}
