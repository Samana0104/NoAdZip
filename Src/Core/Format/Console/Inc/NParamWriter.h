#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Makes the facts about a game for the PlayStation (PARAM.SFO) from a table
class NParamWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
