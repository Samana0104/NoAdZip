#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of the Free Lossless Audio Codec (.flac)
class NFlacFormat final : public NAudioFormat
{
public:
    // What the first block of a FLAC file says
    struct NInfo
    {
        NSoundFormat format;
        std::optional<quint64> count; // of samples in each channel
    };

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;

    // Reads one of the blocks in front of the sound. Ogg and MP4 files hold the same blocks.
    static void ReadBlock(quint8 kind, const QByteArray& data, NInfo& info, NAudioContent& content);
};

}
