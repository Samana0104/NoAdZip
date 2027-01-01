#include "NFirmwareFormat.h"

#include "NFirmwareParser.h"

namespace NoAdZip
{

QStringList NFirmwareFormat::GetSuffixes() const
{
    return { QStringLiteral("fd"), QStringLiteral("fv"), QStringLiteral("cap"), QStringLiteral("rom") };
}

bool NFirmwareFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    constexpr quint64 UNIT = 4096;
    constexpr quint64 MAX_SEARCH = 64ULL * 1024 * 1024; // no chip is larger than that
    bool isMatch = NFirmwareParser::IsImage(file.Peek(0, HEAD_SIZE), file.GetSize());
    if(!isMatch && file.GetSize() > 0 && file.GetSize() % UNIT == 0 && file.GetSize() <= MAX_SEARCH)
    {
        isMatch = NFirmwareParser::FindVolume(file.Peek(0, static_cast<size_t>(file.GetSize())), 0).has_value();
    }
    return isMatch;
}

NArchiveReaderPtr NFirmwareFormat::Open(const NFileReaderPtr& file) const
{
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    auto reader = std::make_unique<NPackedReader>();
    NFirmwareParser(*reader).Parse(file->ReadBlock(0, file->GetSize()));
    return reader;
}

}
