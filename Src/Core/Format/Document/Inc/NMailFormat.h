#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Mails (eml, emlx), web pages in one file (mht), and mailboxes (mbox)
class NMailFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
