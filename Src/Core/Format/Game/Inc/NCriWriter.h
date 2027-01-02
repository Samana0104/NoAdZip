#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packs for games with tools from CRI: files (cpk), and sounds (awb). Sounds that are not ready for these games become ADX.
class NCriWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
