// Quantum follows libmspack, copyright (C) 2003-2023 Stuart Caie, based on an implementation by Matthew Russotto.
// So this file is under the GNU LGPL version 2.1 (Licenses/LGPL-2.1.txt), unlike the rest of NoAdZip.
// Rewritten in C++ and changed for NoAdZip in 2026.
#pragma once

#include "NInputBuffer.h"
#include "NMsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// Quantum, an old method of cabinet files. It is LZ77 with an arithmetic coder, and starts the coder again for each frame.
class NQuantumDecoder final : public NWindowDecoder
{
public:
    static constexpr quint32 MIN_WINDOW_BITS = 10;
    static constexpr quint32 MAX_WINDOW_BITS = 21;
    static constexpr quint8 FRAME_END = 0xFF; // the byte after each frame

    NQuantumDecoder(NInputPtr input, quint32 windowBits, quint64 size);

protected:
    void Decode() override;

private:
    // Symbols with their frequencies, which change with each symbol
    class NModel final
    {
    public:
        void Init(quint32 first, size_t count);
        void Update();

        struct NSymbol
        {
            quint16 value;
            quint16 total; // the frequency of this symbol and all symbols after it
        };
        std::array<NSymbol, 65> symbols{};
        size_t size = 0;

    private:
        int updatesLeft = 0; // until the symbols are sorted
    };

    [[nodiscard]] quint32 DecodeSymbol(NModel& model);
    [[nodiscard]] size_t ReadDistance(NModel& model);
    void StartFrame();

    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
    size_t frameLeft = 0;
    quint32 high = 0;
    quint32 low = 0;
    quint32 code = 0;
    bool isStarted = false;
    NModel selector;
    std::array<NModel, 4> literals;
    std::array<NModel, 3> distances; // for matches of 3 bytes, of 4 bytes, and longer ones
    NModel lengths;
};

}
