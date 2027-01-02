#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of Ragnarok Online (grf, gpf)
class NGravityFormat final : public NArchiveFormat
{
public:
    static constexpr QLatin1StringView MAGIC{ "Master of Magic" };
    static constexpr quint64 HEAD_SIZE = 46;
    static constexpr quint32 VERSION = 0x200;
    static constexpr quint32 COUNT_EXTRA = 7; // the number of files is stored with this added
    static constexpr quint8 IS_FILE = 1;

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
