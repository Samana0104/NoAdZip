#include "NSwitchFormat.h"

#include "NGamePack.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView PACKAGE_MAGIC{ "PFS0" };
constexpr QByteArrayView CARD_MAGIC{ "HFS0" };
constexpr quint64 CARD_HEAD = 0x100;

struct NFile
{
    QString name;
    NExtent data;
};

// Both kinds start with the number of files, their places, and their names. A card has a hash for each one too.
std::vector<NFile> ReadList(const NFileReader& file, quint64 offset)
{
    constexpr quint64 HEAD_SIZE = 16;
    constexpr quint64 PACKAGE_ITEM = 24;
    constexpr quint64 CARD_ITEM = 64;
    NByteParser head(file.ReadBlock(offset, HEAD_SIZE));
    const QByteArray magic = head.ReadBytes(sizeof(quint32));
    if(magic != PACKAGE_MAGIC && magic != CARD_MAGIC)
    {
        ThrowDamaged();
    }
    const quint64 itemSize = magic == CARD_MAGIC ? CARD_ITEM : PACKAGE_ITEM;
    const quint32 count = head.ReadLe32();
    const quint32 namesSize = head.ReadLe32();
    NGamePack::CheckCount(count, itemSize, file.GetSize() - offset);
    const QByteArray items = file.ReadBlock(offset + HEAD_SIZE, count * itemSize);
    const QByteArray names = file.ReadBlock(offset + HEAD_SIZE + count * itemSize, namesSize);
    const quint64 dataStart = offset + HEAD_SIZE + count * itemSize + namesSize;
    std::vector<NFile> files;
    for(quint32 index = 0; index < count; index++)
    {
        NByteParser item(items);
        item.Seek(index * itemSize);
        const quint64 start = item.ReadLe64();
        const quint64 size = item.ReadLe64();
        NByteParser name(names);
        name.Seek(item.ReadLe32());
        if(start > file.GetSize() - dataStart || size > file.GetSize() - dataStart - start)
        {
            ThrowDamaged();
        }
        files.push_back({ NGamePack::CleanPath(NNameDecoder::Decode(name.ReadCString())), { dataStart + start, size } });
    }
    return files;
}

}

QStringList NSwitchFormat::GetSuffixes() const
{
    return { QStringLiteral("nsp"), QStringLiteral("xci"), QStringLiteral("nsz"), QStringLiteral("xcz"), QStringLiteral("pfs0"), QStringLiteral("hfs0") };
}

bool NSwitchFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(0, sizeof(quint32));
    const bool isMatch = magic == PACKAGE_MAGIC || magic == CARD_MAGIC || (file.Peek(CARD_HEAD, sizeof(quint32)) == "HEAD" && file.GetSize() > CARD_LIST);
    return isMatch;
}

NArchiveReaderPtr NSwitchFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray magic = file->Peek(0, sizeof(quint32));
    auto reader = std::make_unique<NPackedReader>();
    const bool isCard = magic != PACKAGE_MAGIC && magic != CARD_MAGIC;
    const quint64 start = isCard ? NByteParser(file->ReadBlock(CARD_LIST, sizeof(quint64))).ReadLe64() : 0;
    if(start >= file->GetSize())
    {
        ThrowDamaged();
    }
    for(const NFile& item : ReadList(*file, start))
    {
        if(isCard && file->Peek(item.data.offset, sizeof(quint32)) == CARD_MAGIC)
        {
            for(const NFile& inner : ReadList(*file, item.data.offset))
            {
                NGamePack::AddStored(*reader, file, item.name + QLatin1Char('/') + inner.name, inner.data);
            }
        }
        else
        {
            NGamePack::AddStored(*reader, file, item.name, item.data);
        }
    }
    return reader;
}

}
