#pragma once

#include "NAudioFormat.h"
#include "NHcaDecoder.h"

namespace NoAdZip
{

// HCA, the sound of many games with tools from CRI. It can be encrypted with a key.
class NHcaFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;

    // The table for the frames of a file. packKey: of the pack that the file comes from, or 0. Throws KEY_NEEDED or WRONG_KEY.
    [[nodiscard]] static NHcaDecoder::NCipherTable FindCipher(const NFileReader& file, const NHcaHead& head, quint16 packKey);
};

}
