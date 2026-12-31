#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Sound that is not packed, but whose samples look different from the ones in WAV files
class NPcmSource final : public NByteSource
{
public:
    // The two ways of telephones to store 14 bits in one byte
    enum class NLaw
    {
        NONE,
        MU,
        A
    };

    struct NLayout
    {
        size_t sampleSize = 2; // in bytes
        bool isBigEndian = false;
        bool hasOtherSign = false; // WAV files store samples of one byte without a sign, and others with one.
        NLaw law = NLaw::NONE;

        // True if WAV files store the samples in the same way.
        [[nodiscard]] bool IsUsual() const;
    };

    NPcmSource(NSourcePtr source, const NLayout& layout);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void Fill();

    NSourcePtr source;
    NLayout layout;
    std::vector<quint8> buffer;
    size_t position = 0;
};

}
