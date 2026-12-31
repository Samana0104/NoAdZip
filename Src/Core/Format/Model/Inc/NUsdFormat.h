#pragma once

#include "NArchiveFormat.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Universal Scene Description, as binary data or as text (.usd, .usdc, .usda). A .usdz file is a zip archive with such a file inside.
class NUsdFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // Opens another file of the scene. path: starts where the path of the first file starts. Returns nullptr if there is no such file.
    using NOpenFile = std::function<NFileReaderPtr(const QString& path)>;

    // Adds the model to the files of an archive that has it inside.
    static void Append(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NOpenFile& openFile);
};

}
