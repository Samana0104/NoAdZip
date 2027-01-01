#include "NParamFormat.h"

#include "NGamePack.h"
#include "NParamTable.h"

namespace NoAdZip
{

QStringList NParamFormat::GetSuffixes() const
{
    return { QStringLiteral("sfo") };
}

bool NParamFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(NParamTable::MAGIC.size())) == NParamTable::MAGIC;
    return isMatch;
}

NArchiveReaderPtr NParamFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 MAX_SIZE = 16 * 1024 * 1024;
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    auto reader = std::make_unique<NPackedReader>();
    NGamePack::AddText(*reader, QStringLiteral("param.csv"), NParamTable(file->ReadBlock(0, file->GetSize())).MakeCsv());
    return reader;
}

}
