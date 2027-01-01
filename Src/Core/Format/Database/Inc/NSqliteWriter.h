#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// SQLite databases. Every CSV file becomes a table, with its first row as the names of the columns.
class NSqliteWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
