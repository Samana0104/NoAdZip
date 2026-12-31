#pragma once

#include "NArchiveFormat.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Collada scenes (.dae), an XML format that many programs share
class NColladaFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // Adds the model to the files of an archive that has it inside.
    static void Append(NPackedReader& reader, const NFileReaderPtr& file);
};

}
