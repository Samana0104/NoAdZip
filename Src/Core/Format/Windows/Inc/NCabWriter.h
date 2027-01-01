#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Cabinets of Windows, packed with MSZIP. They have no empty folders.
class NCabWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // The same for cabinets inside of other files. The start is not right until the returned bytes replace it.
    [[nodiscard]] static std::vector<quint8> WriteFiles(const QList<NPackItem>& files, const NPackInput& input, NPackLevel level, NByteSink& out);
};

}
