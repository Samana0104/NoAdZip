#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// winmail.dat, which Outlook attaches to mails for other programs (TNEF)
class NTnefFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
