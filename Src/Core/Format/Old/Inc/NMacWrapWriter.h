#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// One file with its resources: BinHex for mails, and MacBinary for other ways to send it
class NMacWrapWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
