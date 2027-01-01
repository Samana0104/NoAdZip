#pragma once

#include "NPacketDecoder.h"
#include "NVorbisSetup.h"

namespace NoAdZip
{

// Sound of Vorbis. Each packet only needs the one before it.
class NVorbisDecoder final : public NPacketDecoder
{
public:
    explicit NVorbisDecoder(std::shared_ptr<const NVorbisSetup> setup);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

    // The format of the samples. Vorbis has its own order of channels.
    [[nodiscard]] static NSoundFormat GetFormat(const NVorbisSetup& setup);
    // For each channel of a WAV file, the one of Vorbis or Opus
    [[nodiscard]] static std::vector<size_t> GetOrder(size_t channels);

private:
    using NSpectrum = std::vector<float>;

    // Returns the spectrum of each channel. Empty if the packet has no sound
    [[nodiscard]] std::vector<NSpectrum> ReadSpectra(NVorbisBits& bits, const NVorbisSetup::NMode& mode) const;
    void ReadResidue(NVorbisBits& bits, const NVorbisSetup::NResidue& residue, const std::vector<NSpectrum*>& spectra, const std::vector<bool>& isSilent) const;
    void ReadParts(NVorbisBits& bits, const NVorbisSetup::NResidue& residue, const std::vector<NSpectrum*>& spectra, const std::vector<bool>& isSilent) const;

    std::shared_ptr<const NVorbisSetup> setup;
    std::vector<size_t> order;
    std::vector<std::vector<float>> rest; // the second half of the last block, for each channel
};

}
