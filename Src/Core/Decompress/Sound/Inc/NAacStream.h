#pragma once

#include "NAacTables.h"

namespace NoAdZip
{

// How the spectrum of a packet is split. Both channels of a pair can share it.
struct NAacLayout
{
    enum NSequence : quint8
    {
        LONG = 0,
        START = 1,
        SHORT = 2,
        STOP = 3
    };

    NSequence sequence = LONG;
    bool isKaiser = false;           // the shape of the falling half of the window
    size_t bandCount = 0;            // that are not zero
    std::vector<quint8> groups{ 1 }; // how many short windows share their factors
    std::vector<bool> predicted;     // bands of the main profile
    quint8 resetGroup = 0;           // of the predictors, or 0

    void Read(NBitSpan& bits, size_t rateIndex, bool canPredict);
    [[nodiscard]] bool IsShort() const;
};

// The spectrum of one channel in a packet
class NAacStream final
{
public:
    static constexpr size_t SIZE = NAacTables::FRAME_SIZE;

    // A filter over the spectrum, which shapes the noise in time
    struct NFilter
    {
        size_t start = 0;
        size_t end = 0;
        bool isBackward = false;
        std::vector<float> factors;
    };

    // Reads the numbers. Throws DAMAGED. hasLayout: the layout is known already
    void Read(NBitSpan& bits, size_t rateIndex, bool hasLayout, bool canPredict);
    // Turns them into the spectrum. Noise uses the random numbers.
    void MakeValues(quint32& random);
    // Gives this channel the noise of the other one, in the bands where a pair has the same.
    void CopyNoise(const NAacStream& other, const std::vector<bool>& isShared);
    void Filter();

    [[nodiscard]] quint8 GetBook(size_t group, size_t band) const;
    [[nodiscard]] int GetFactor(size_t group, size_t band) const;
    // Calls a function for each band of each window with the group, the band, and the range of values.
    template <typename TUse>
    void ForBands(const TUse& use) const
    {
        const std::span<const quint16> bands = NAacTables::GetBands(this->rateIndex, this->layout.IsShort());
        size_t window = 0;
        for(size_t group = 0; group < this->layout.groups.size(); group++)
        {
            for(size_t repeat = 0; repeat < this->layout.groups[group]; repeat++, window++)
            {
                for(size_t band = 0; band < this->layout.bandCount; band++)
                {
                    use(group, band, window * NAacTables::SHORT_SIZE + bands[band], window * NAacTables::SHORT_SIZE + bands[band + 1]);
                }
            }
        }
    }

    NAacLayout layout;
    std::array<float, SIZE> values{};

private:
    void ReadBooks(NBitSpan& bits);
    void ReadFactors(NBitSpan& bits, int gain);
    void ReadPulses(NBitSpan& bits);
    void ReadFilters(NBitSpan& bits);
    void ReadNumbers(NBitSpan& bits);

    size_t rateIndex = 0;
    std::vector<quint8> books; // for each band of each group
    std::vector<int> factors;
    std::vector<std::pair<size_t, int>> pulses; // places and sizes of single high values
    std::vector<NFilter> filters;
    std::array<qint32, SIZE> numbers{};
};

}
