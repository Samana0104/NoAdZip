#pragma once

#include "NArchiveFormat.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// The Additive Manufacturing File format (.amf), XML for 3D printers. Some of these files are zip archives with the XML file inside.
class NAdditiveFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // Adds the model to the files of an archive that has it inside.
    static void Append(NPackedReader& reader, const NFileReaderPtr& file);
};

}
