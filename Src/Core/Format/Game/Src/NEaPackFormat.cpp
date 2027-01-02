#include "NEaPackFormat.h"

#include "NGamePack.h"

namespace NoAdZip
{

QStringList NEaPackFormat::GetSuffixes() const
{
    return { QStringLiteral("big") };
}

bool NEaPackFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 HEAD_SIZE = 16;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.size() == static_cast<qsizetype>(HEAD_SIZE) && (head.startsWith("BIGF") || head.startsWith("BIG4"));
    return isMatch;
}

NArchiveReaderPtr NEaPackFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 COUNT_OFFSET = 8;
    constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
    constexpr quint64 MIN_ITEM_SIZE = 9;
    NByteParser list(file->ReadBlock(0, std::min(file->GetSize(), MAX_LIST_SIZE)));
    list.Seek(COUNT_OFFSET);
    const quint32 count = list.ReadBe32();
    list.Skip(sizeof(quint32)); // the size of this list
    NGamePack::CheckCount(count, MIN_ITEM_SIZE, list.GetLeft());
    auto reader = std::make_unique<NPackedReader>();
    for(quint32 index = 0; index < count; index++)
    {
        const quint64 offset = list.ReadBe32();
        const quint64 size = list.ReadBe32();
        const QString path = NGamePack::CleanPath(list.ReadCString());
        NGamePack::AddStored(*reader, file, path, { offset, size });
    }
    return reader;
}

}
