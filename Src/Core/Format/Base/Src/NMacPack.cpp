#include "NMacPack.h"

namespace NoAdZip
{

NMacPack::NMacPack(const QList<NPackItem>& items, const NPackInput& input)
    : input(input)
{
    QHash<QString, const NPackItem*> files;
    for(const NPackItem& item : items)
    {
        if(!item.isDirectory)
        {
            files.insert(item.path, &item);
        }
    }
    for(const NPackItem& item : items)
    {
        const NPackItem* const side = files.value(NMacFile::GetResourcePath(item.path));
        if(!item.isDirectory && side && NMacFile::IsResourceFile(*input.Open(*side)))
        {
            this->sides.insert(item.path, side);
        }
    }
}

bool NMacPack::IsSide(const NPackItem& item) const
{
    const qsizetype start = item.path.lastIndexOf(QLatin1Char('/')) + 1;
    const bool isSide = QStringView(item.path).sliced(start).startsWith(QLatin1StringView("._")) && this->sides.value(item.path.first(start) + item.path.sliced(start + 2)) == &item;
    return isSide;
}

NMacPack::NSide NMacPack::Read(const NPackItem& item) const
{
    NSide side;
    const NPackItem* const file = this->sides.value(item.path);
    if(file)
    {
        const QByteArray bytes = this->input.Read(*file);
        NExtent resource;
        side.mac = NMacFile::ReadResourceFile(bytes, resource).value_or(NMacFile());
        side.resource = bytes.sliced(static_cast<qsizetype>(resource.offset), static_cast<qsizetype>(resource.size));
    }
    side.mac.name = NMacFile::EncodeName(item.path.section(QLatin1Char('/'), -1), MAX_NAME);
    side.mac.modified = NMacFile::EncodeTime(item.modified);
    side.mac.created = side.mac.modified;
    return side;
}

}
