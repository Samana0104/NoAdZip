#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// SQLite databases. Each table becomes a CSV file, and schema.sql has the statements that made the tables, relations, indexes and views.
class NSqliteFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
