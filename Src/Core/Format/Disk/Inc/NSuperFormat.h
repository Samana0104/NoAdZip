#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The "super" partition of Android, which holds several logical partitions. They become image files, as the tools for phones need them.
class NSuperFormat final : public NArchiveFormat
{
public:
    static constexpr quint32 PLACE_MAGIC = 0x616C4467;
    static constexpr quint32 LIST_MAGIC = 0x414C5030;
    static constexpr quint64 PLACE_OFFSET = 4096; // where the size of the lists is. A copy follows.
    static constexpr quint64 PLACE_SIZE = 4096;
    static constexpr quint64 SECTOR_SIZE = 512;
    static constexpr qsizetype HASH_SIZE = 32;
    static constexpr qsizetype NAME_SIZE = 36;

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
