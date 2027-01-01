#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Splits sound into 32 bands of the same width, and joins bands back into sound. Each band has one value for 32 samples.
class NBandFilter final
{
public:
    using NComplex = std::complex<float>;

    static constexpr size_t STEP_COUNT = 32; // in a packet
    static constexpr size_t LOW_COUNT = 32;  // bands that the sound is split into
    static constexpr size_t BAND_COUNT = 64; // bands that are joined, twice as many as there were

    using NLowBands = std::array<std::array<NComplex, LOW_COUNT>, STEP_COUNT>;
    using NBands = std::array<std::array<NComplex, BAND_COUNT>, STEP_COUNT>;

    class NSplitter final
    {
    public:
        // sound: LOW_COUNT samples for each step
        void Run(std::span<const float> sound, NLowBands& bands);

    private:
        static constexpr size_t REST_SIZE = 288; // samples before the packet

        std::array<float, REST_SIZE + STEP_COUNT * LOW_COUNT> samples{};
    };

    class NJoiner final
    {
    public:
        // bandCount: 64, or 32 if the sound keeps its rate
        explicit NJoiner(size_t bandCount);

        void Run(const NBands& bands, std::vector<float>& sound);

    private:
        static constexpr size_t REST_COUNT = 9; // steps before the packet

        size_t bandCount;
        std::vector<NComplex> turns; // for each band, with its scale
        std::vector<float> waves;    // twice as many as bands for each step
    };

    NBandFilter() = delete;
};

}
