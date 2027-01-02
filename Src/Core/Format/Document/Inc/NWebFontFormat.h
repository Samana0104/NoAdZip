#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Fonts for web pages (WOFF and WOFF2)
class NWebFontFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    static constexpr QLatin1StringView INFO_NAME{ "metadata.xml" };
    static constexpr QLatin1StringView PRIVATE_NAME{ "private.bin" };
};

}
