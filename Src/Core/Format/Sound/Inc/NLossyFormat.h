#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound that this app cannot unpack, because its codec loses a part of it or is not public: MP3, AAC, Musepack, WMA, TAK, and
// OptimFROG. The files still give their pictures and texts.
class NLossyFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
