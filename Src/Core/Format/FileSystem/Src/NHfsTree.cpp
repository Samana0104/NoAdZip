#include "NHfsTree.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t DESCRIPTOR_SIZE = 14;
constexpr size_t HEADER_RECORD_SIZE = 106;
constexpr size_t USER_RECORD_SIZE = 128;
constexpr qint8 KIND_LEAF = -1;
constexpr qint8 KIND_INDEX = 0;
constexpr qint8 KIND_HEADER = 1;

}

NHfsTree::NHfsTree(quint32 nodeSize, quint16 maxKeySize, bool hasNames)
    : nodeSize(nodeSize)
    , maxKeySize(maxKeySize)
    , hasNames(hasNames)
{
    this->levels.emplace_back();
}

size_t NHfsTree::GetKeySize(const std::vector<quint8>& record)
{
    return sizeof(quint16) + qFromBigEndian<quint16>(record.data());
}

void NHfsTree::AddRecord(std::vector<NNode>& level, std::vector<quint8> record) const
{
    // Each record has its place at the end of the node, and so does the free room.
    const size_t recordSize = record.size() + sizeof(quint16);
    if(level.empty() || DESCRIPTOR_SIZE + sizeof(quint16) + level.back().size + recordSize > this->nodeSize)
    {
        level.emplace_back();
    }
    level.back().size += recordSize;
    level.back().records.push_back(std::move(record));
}

void NHfsTree::Add(const std::vector<quint8>& key, const std::vector<quint8>& value)
{
    std::vector<quint8> record = key;
    record.insert(record.end(), value.begin(), value.end());
    AddRecord(this->levels.front(), std::move(record));
    this->recordCount++;
}

QByteArray NHfsTree::MakeNode(const NNode& node, qint8 kind, quint8 height, quint32 next, quint32 previous) const
{
    NByteBuilder builder;
    builder.AddBe(next);
    builder.AddBe(previous);
    builder.AddU8(static_cast<quint8>(kind));
    builder.AddU8(height);
    builder.AddBe(static_cast<quint16>(node.records.size()));
    builder.AddBe(quint16{ 0 });
    std::vector<quint16> places;
    for(const std::vector<quint8>& record : node.records)
    {
        places.push_back(static_cast<quint16>(builder.GetBytes().size()));
        builder.AddBytes(record);
    }
    places.push_back(static_cast<quint16>(builder.GetBytes().size()));
    builder.AddBytes(QByteArray(static_cast<qsizetype>(this->nodeSize - places.size() * sizeof(quint16) - builder.GetBytes().size()), '\0'));
    for(auto place = places.rbegin(); place != places.rend(); ++place)
    {
        builder.AddBe(*place);
    }
    return QByteArray(builder.GetBytes());
}

QByteArray NHfsTree::MakeHeader(quint32 nodeCount, quint32 rootNode) const
{
    constexpr quint32 HAS_BIG_KEYS = 2;
    constexpr quint32 HAS_VARIABLE_KEYS = 4;
    constexpr quint8 COMPARES_BYTES = 0xBC;
    constexpr size_t RESERVED_SIZE = 64;
    constexpr size_t PLACES_SIZE = 4 * sizeof(quint16);
    const size_t leafCount = this->levels.front().size();
    NNode node;
    NByteBuilder header;
    header.AddBe(static_cast<quint16>(rootNode == 0 ? 0 : this->levels.size()));
    header.AddBe(rootNode);
    header.AddBe(this->recordCount);
    header.AddBe(quint32{ leafCount > 0 });
    header.AddBe(static_cast<quint32>(leafCount));
    header.AddBe(static_cast<quint16>(this->nodeSize));
    header.AddBe(this->maxKeySize);
    header.AddBe(nodeCount);
    header.AddBe(quint32{ 0 }); // free nodes
    header.AddBe(quint16{ 0 });
    header.AddBe(this->nodeSize); // how much the file grows at once
    header.AddU8(0);
    header.AddU8(this->hasNames ? COMPARES_BYTES : 0);
    header.AddBe(HAS_BIG_KEYS | (this->hasNames ? HAS_VARIABLE_KEYS : 0));
    header.AddBytes(QByteArray(RESERVED_SIZE, '\0'));
    node.records.push_back(header.GetBytes());
    node.records.emplace_back(USER_RECORD_SIZE);
    // One bit for each node that is in use
    std::vector<quint8> map(this->nodeSize - DESCRIPTOR_SIZE - HEADER_RECORD_SIZE - USER_RECORD_SIZE - PLACES_SIZE);
    if(nodeCount > map.size() * 8)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    for(quint32 index = 0; index < nodeCount; index++)
    {
        map[index / 8] |= static_cast<quint8>(0x80 >> index % 8);
    }
    node.records.push_back(std::move(map));
    const QByteArray bytes = MakeNode(node, KIND_HEADER, 0, 0, 0);
    return bytes;
}

QByteArray NHfsTree::Finish()
{
    // Node 0 is the header. The leaves follow, and then each level above them.
    quint32 firstNode = 1;
    QByteArray nodes;
    if(this->levels.front().empty())
    {
        const QByteArray empty = MakeHeader(firstNode, 0);
        return empty;
    }
    for(size_t height = 0; height < this->levels.size(); height++)
    {
        const std::vector<NNode>& level = this->levels[height];
        const quint32 count = static_cast<quint32>(level.size());
        std::vector<NNode> above;
        for(quint32 index = 0; index < count; index++)
        {
            const quint32 number = firstNode + index;
            nodes += MakeNode(level[index], height == 0 ? KIND_LEAF : KIND_INDEX, static_cast<quint8>(height + 1), index + 1 < count ? number + 1 : 0, index > 0 ? number - 1 : 0);
            const std::vector<quint8>& first = level[index].records.front();
            NByteBuilder link;
            link.AddBytes(std::span(first).first(GetKeySize(first)));
            link.AddBe(number);
            AddRecord(above, link.GetBytes());
        }
        firstNode += count;
        if(count > 1)
        {
            this->levels.push_back(std::move(above));
        }
    }
    const QByteArray tree = MakeHeader(firstNode, firstNode - 1) + nodes;
    return tree;
}

}
