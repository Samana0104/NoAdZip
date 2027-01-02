#pragma once

#include "NBitSpan.h"
#include "NHcaHead.h"
#include "NPacketDecoder.h"

namespace NoAdZip
{

// Sound of HCA. Each frame only needs the one before it.
class NHcaDecoder final : public NPacketDecoder
{
public:
    // What each byte of an encrypted frame stands for
    using NCipherTable = std::array<quint8, 256>;

    NHcaDecoder(const NHcaHead& head, const NCipherTable& cipher);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

    // True if a frame makes sense with this table. Most wrong keys give numbers that are not allowed, or data behind the end.
    [[nodiscard]] static bool IsRight(const NHcaHead& head, const NCipherTable& cipher, std::span<const quint8> packet);

private:
    static constexpr size_t SIZE = NHcaHead::PART_SIZE;
    using NSpectrum = std::array<float, SIZE>;

    struct NChannel
    {
        NHcaHead::NRole role = NHcaHead::NRole::ALONE;
        size_t bandCount = 0;             // that are stored
        std::array<quint8, SIZE> sizes{}; // of the values. The sizes of the groups are at the end.
        std::array<quint8, SIZE> steps{}; // how fine the values are
        std::array<float, SIZE> factors{};
        std::array<quint8, NHcaHead::PART_COUNT> balance{}; // how loud the second channel of a pair is
        std::vector<quint8> empty;                          // bands without values
        std::vector<quint8> filled;
        NSpectrum rest{}; // of the last block
    };

    // Returns false if the numbers are not allowed.
    [[nodiscard]] bool ReadSizes(NBitSpan& bits, NChannel& channel) const;
    [[nodiscard]] bool ReadBalance(NBitSpan& bits, NChannel& channel) const;
    void SetSteps(NChannel& channel, quint32 level) const;
    static void ReadValues(NBitSpan& bits, const NChannel& channel, NSpectrum& spectrum);
    void AddNoise(const NChannel& channel, NSpectrum& spectrum);
    void AddHighBands(const NChannel& channel, NSpectrum& spectrum) const;
    void Mix(size_t part, std::vector<NSpectrum>& spectra) const;
    static void Join(const NSpectrum& spectrum, NChannel& channel, NSpectrum& samples);
    // Reads everything in front of the values.
    [[nodiscard]] bool ReadStart(NBitSpan& bits);

    NHcaHead head;
    NCipherTable cipher;
    std::vector<quint8> curve; // how well ears hear each band
    std::vector<NChannel> channels;
    quint32 random = 1;
};

}
