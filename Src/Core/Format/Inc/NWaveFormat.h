#pragma once

#include "NAudioFormat.h"
#include "NPcmSource.h"

namespace NoAdZip
{

// Sound that is not packed: WAV, RF64, Sony Wave64 (.w64), AIFF, and the sound of Sun and NeXT (.au)
class NWaveFormat final : public NAudioFormat
{
public:
    struct NHead
    {
        NSoundFormat format; // of the WAV file that comes out
        NPcmSource::NLayout layout;
        NExtent data;
        QString codec;
        bool isWav = false;   // RIFF or RF64
        bool isKnown = false; // this app can read the samples
        NSoundTags tags;
    };

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;

    // Reads everything but the samples. Throws DAMAGED if there are none.
    [[nodiscard]] static NHead ReadHead(const NFileReader& file);
};

}
