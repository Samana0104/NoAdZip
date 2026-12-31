#include "NNarcFormat.h"

#include "NNitroFiles.h"

namespace NoAdZip
{

QStringList NNarcFormat::GetSuffixes() const
{
    return { QStringLiteral("narc") };
}

bool NNarcFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NNitroFiles::IsNarc(file);
    return isMatch;
}

NArchiveReaderPtr NNarcFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NNitroFiles(*reader).AddNarc(file, QString());
    return reader;
}

}
