#include "NJaiFormat.h"

#include <QtEndian>

#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MARK{ "simp\1\0\0\0", 8 };

}

QStringList NJaiFormat::GetSuffixes() const
{
    return { QStringLiteral("package") };
}

bool NJaiFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(MARK.size())) == MARK;
    return isMatch;
}

NArchiveReaderPtr NJaiFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 PLACE_OFFSET = 16;
    constexpr quint64 LIST_HEAD_SIZE = 64;
    constexpr quint64 MAX_LIST_SIZE = 1024ULL * 1024 * 1024;
    constexpr quint64 MIN_ITEM_SIZE = 21;
    const quint64 listStart = qFromLittleEndian<quint64>(file->ReadBlock(PLACE_OFFSET, sizeof(quint64)).constData());
    if(listStart > file->GetSize() || file->GetSize() - listStart > MAX_LIST_SIZE)
    {
        ThrowDamaged();
    }
    NByteParser list(file->ReadBlock(listStart, file->GetSize() - listStart));
    if(list.ReadBytes(4) != "toc!")
    {
        ThrowDamaged();
    }
    list.Skip(sizeof(quint32));
    const quint64 count = list.ReadLe64();
    list.Seek(LIST_HEAD_SIZE);
    NGamePack::CheckCount(count, MIN_ITEM_SIZE, list.GetLeft());
    auto reader = std::make_unique<NPackedReader>();
    for(quint64 index = 0; index < count; index++)
    {
        const quint32 nameSize = list.ReadLe32();
        const QString path = NGamePack::CleanPath(list.ReadBytes(nameSize));
        list.Skip(1);
        const quint64 size = list.ReadLe64();
        const quint64 offset = list.ReadLe64();
        NGamePack::AddStored(*reader, file, path, { offset, size });
    }
    return reader;
}

}
