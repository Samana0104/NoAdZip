#include "NWwiseFormat.h"

#include "NArchiveError.h"
#include "NWwiseSound.h"

namespace NoAdZip
{

QStringList NWwiseFormat::GetSuffixes() const
{
    return { QStringLiteral("wem") };
}

bool NWwiseFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NWwiseSound::IsMatch(file.Peek(0, NWwiseSound::START_SIZE));
    return isMatch;
}

NAudioContent NWwiseFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint64 MAX_SIZE = 512ULL * 1024 * 1024;
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const NWwiseSound sound(file->ReadBlock(0, file->GetSize()));
    NAudioContent content;
    content.codec = sound.GetCodec();
    content.sound = sound.MakeSound();
    return content;
}

}
