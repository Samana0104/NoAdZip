#include "NIcuFormat.h"

#include <QtEndian>

#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype HEADER_SIZE = 24;
constexpr quint64 ITEM_SIZE = 8; // where the name is, where the data is

}

QStringList NIcuFormat::GetSuffixes() const
{
    return { QStringLiteral("dat") };
}

bool NIcuFormat::IsMatch(const NFileReader& file) const
{
    constexpr qsizetype MAGIC_START = 2;
    constexpr qsizetype KIND_START = 12;
    constexpr qsizetype ORDER_START = 8;
    const QByteArray data = file.Peek(0, HEADER_SIZE);
    const bool isMatch = data.size() == HEADER_SIZE && data.sliced(MAGIC_START).startsWith("\xDA\x27") && data.sliced(KIND_START).startsWith("CmnD") && data.at(ORDER_START) == '\0';
    return isMatch;
}

NArchiveReaderPtr NIcuFormat::Open(const NFileReaderPtr& file) const
{
    const quint64 start = qFromLittleEndian<quint16>(file->ReadBlock(0, sizeof(quint16)).constData());
    const quint32 count = qFromLittleEndian<quint32>(file->ReadBlock(start, sizeof(quint32)).constData());
    NGamePack::CheckCount(count, ITEM_SIZE, file->GetSize());
    NByteParser places(file->ReadBlock(start + sizeof(quint32), count * ITEM_SIZE));
    std::vector<std::pair<quint64, quint64>> items;
    for(quint32 index = 0; index < count; index++)
    {
        const quint64 name = places.ReadLe32();
        const quint64 data = places.ReadLe32();
        items.emplace_back(name, data);
    }
    auto reader = std::make_unique<NPackedReader>();
    const quint64 namesStart = sizeof(quint32) + count * ITEM_SIZE;
    const quint64 dataStart = items.empty() ? namesStart : items.front().second;
    if(dataStart < namesStart)
    {
        ThrowDamaged();
    }
    NByteParser names(file->ReadBlock(start + namesStart, dataStart - namesStart));
    for(size_t index = 0; index < items.size(); index++)
    {
        const quint64 end = index + 1 < items.size() ? items[index + 1].second : file->GetSize() - start;
        if(items[index].first < namesStart || items[index].second > end)
        {
            ThrowDamaged();
        }
        names.Seek(items[index].first - namesStart);
        NGamePack::AddStored(*reader, file, NGamePack::CleanPath(names.ReadCString()), { start + items[index].second, end - items[index].second });
    }
    return reader;
}

}
