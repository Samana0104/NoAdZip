#pragma once

#include "NLzhCode.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The data of SQZ archives: LHA with other tables for the lengths and distances
class NSqzDecoder final : public NWindowDecoder
{
public:
    // method: 1 to 4. size: of the unpacked data
    NSqzDecoder(NInputPtr input, unsigned method, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t MAIN_SYMBOLS = 511;
    static constexpr size_t LENGTH_SYMBOLS = 19;
    static constexpr size_t DISTANCE_SYMBOLS = 31;

    void ReadBlockHeader();
    void ReadMainCode();
    [[nodiscard]] size_t ReadLength(quint32 symbol);
    [[nodiscard]] size_t ReadDistance();

    NInputPtr input;
    NMsbBitReader bits;
    bool hasLengthSlots = false;   // methods 3 and 4
    bool hasDistanceSlots = false; // methods 2 and 4
    quint64 leftSize;
    quint32 blockLeft = 0; // symbols
    NLzhCode<LENGTH_SYMBOLS, 8> lengthCode;
    NLzhCode<MAIN_SYMBOLS, 11> mainCode;
    NLzhCode<DISTANCE_SYMBOLS, 8> distanceCode;
};

}
