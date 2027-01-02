#include "NPstItem.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NOutlookItem.h"

namespace NoAdZip
{

NPstItem::NPstItem(const NPstFile& file, const NPstFile::NNode& node)
    : file(file)
    , pieces(file.ReadPieces(node))
    , inner(file.ReadInnerNodes(node))
{
    constexpr quint8 HEAP = 0xEC;
    constexpr quint8 VALUES = 0xBC;
    constexpr quint8 TREE = 0xB5;
    constexpr quint8 KEY_SIZE = 2;
    constexpr quint8 VALUE_SIZE = 6;
    constexpr int MAX_LEVEL = 8;
    if(this->pieces.isEmpty())
    {
        ThrowDamaged();
    }
    NByteParser head(this->pieces.first());
    head.Skip(sizeof(quint16)); // where the page map is
    if(head.ReadU8() != HEAP || head.ReadU8() != VALUES)
    {
        ThrowDamaged();
    }
    NByteParser tree(ReadHeap(head.ReadLe32()));
    if(tree.ReadU8() != TREE || tree.ReadU8() != KEY_SIZE || tree.ReadU8() != VALUE_SIZE)
    {
        ThrowDamaged();
    }
    const quint8 level = tree.ReadU8();
    if(level > MAX_LEVEL)
    {
        ThrowDamaged();
    }
    ReadTree(tree.ReadLe32(), level);
}

QByteArray NPstItem::ReadHeap(quint32 id) const
{
    constexpr unsigned KIND_BITS = 5;
    constexpr unsigned INDEX_BITS = 11;
    constexpr unsigned LARGE_INDEX_BITS = 14;
    QByteArray data;
    if(id == 0)
    {
        return data; // an empty value
    }
    const unsigned indexBits = this->file.HasLargePages() ? LARGE_INDEX_BITS : INDEX_BITS;
    const quint32 index = id >> KIND_BITS & ((1U << indexBits) - 1);
    const qsizetype piece = id >> (KIND_BITS + indexBits);
    if(piece >= this->pieces.size() || index == 0)
    {
        ThrowDamaged();
    }
    NByteParser parser(this->pieces[piece]);
    parser.Seek(parser.ReadLe16());
    const quint16 count = parser.ReadLe16();
    parser.Skip(sizeof(quint16)); // freed
    if(index > count)
    {
        ThrowDamaged();
    }
    parser.Skip((index - 1) * sizeof(quint16));
    const quint16 start = parser.ReadLe16();
    const quint16 end = parser.ReadLe16();
    if(end < start)
    {
        ThrowDamaged();
    }
    parser.Seek(start);
    data = parser.ReadBytes(end - start);
    return data;
}

void NPstItem::ReadTree(quint32 id, int level)
{
    constexpr quint64 VALUE_SIZE = 8;
    constexpr quint64 LINK_SIZE = 6;
    constexpr qsizetype MAX_VALUES = 65536;
    NByteParser list(ReadHeap(id));
    while(list.GetLeft() >= (level == 0 ? VALUE_SIZE : LINK_SIZE))
    {
        const quint16 number = list.ReadLe16();
        if(level == 0)
        {
            const quint16 type = list.ReadLe16();
            this->values.insert(number, { type, list.ReadLe32() });
        }
        else
        {
            this->linkCount++;
            if(this->linkCount > MAX_VALUES)
            {
                ThrowDamaged(); // lists that point to each other
            }
            ReadTree(list.ReadLe32(), level - 1);
        }
    }
}

QByteArray NPstItem::Read(quint16 number, quint16 type) const
{
    constexpr quint32 KIND_MASK = 0x1F;
    QByteArray data;
    const auto value = this->values.constFind(number);
    if(value == this->values.constEnd() || value->type != type)
    {
        return data;
    }
    if(type == NOutlookItem::NUMBER)
    {
        const quint32 raw = qToLittleEndian(value->data);
        data = QByteArray(reinterpret_cast<const char*>(&raw), sizeof(raw));
    }
    else if((value->data & KIND_MASK) == 0)
    {
        data = ReadHeap(value->data);
    }
    else
    {
        const auto node = this->inner.constFind(value->data);
        if(node == this->inner.constEnd())
        {
            ThrowDamaged();
        }
        data = this->file.ReadData(*node);
    }
    return data;
}

const NPstFile::NNodes& NPstItem::GetInnerNodes() const
{
    return this->inner;
}

std::optional<std::pair<quint32, NPstFile::NNode>> NPstItem::FindObject(quint16 number) const
{
    std::optional<std::pair<quint32, NPstFile::NNode>> object;
    const QByteArray place = Read(number, NOutlookItem::OBJECT);
    if(place.size() >= static_cast<qsizetype>(sizeof(quint32)))
    {
        const quint32 id = NByteParser(place).ReadLe32();
        const auto node = this->inner.constFind(id);
        object = node == this->inner.constEnd() ? object : std::optional(std::pair(id, *node));
    }
    return object;
}

}
