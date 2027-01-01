#include "NCompoundBuilder.h"

#include <QRegularExpression>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr quint64 SMALL_SECTOR_SIZE = 64;
constexpr quint64 MAX_SMALL_SIZE = 4096; // smaller streams are in small sectors
constexpr quint64 NODE_SIZE = 128;
constexpr quint64 NUMBERS_PER_SECTOR = SECTOR_SIZE / sizeof(quint32);
constexpr quint64 HEADER_TABLE_COUNT = 109; // sectors of the table that the header lists
constexpr quint32 END_OF_CHAIN = 0xFFFFFFFE;
constexpr quint32 TABLE_SECTOR = 0xFFFFFFFD;
constexpr quint32 LIST_SECTOR = 0xFFFFFFFC;
constexpr quint32 FREE_SECTOR = 0xFFFFFFFF;
constexpr quint64 MAX_FILE_SIZE = 0x7FFFFFFF; // for sectors of 512 bytes

quint64 CountSectors(quint64 size, quint64 sectorSize)
{
    return (size + sectorSize - 1) / sectorSize;
}

// Characters that cannot be in file names were written as "[5]" when the document was unpacked.
QString RestoreName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^\\[([0-9]{1,2})\\]"));
    const QRegularExpressionMatch match = pattern.match(name);
    constexpr uint FIRST_PRINTABLE = 0x20;
    const uint code = match.captured(1).toUInt();
    return match.hasMatch() && code < FIRST_PRINTABLE ? QChar(static_cast<char16_t>(code)) + name.sliced(match.capturedLength()) : name;
}

std::vector<quint8> ToBytes(const std::vector<quint32>& numbers)
{
    NByteBuilder builder;
    for(const quint32 number : numbers)
    {
        builder.AddLe(number);
    }
    return builder.GetBytes();
}

}

NCompoundBuilder::NCompoundBuilder(const NPackTree& tree, const NClassId& classId, const NPackInput& input)
    : input(input)
    , classId(classId)
{
    NNode root;
    root.node = &tree.GetRoot();
    root.name = QStringLiteral("Root Entry");
    this->nodes.push_back(root);
    AddFolder(tree.GetRoot(), 0);
}

void NCompoundBuilder::AddFolder(const NPackNode& folder, quint32 parent)
{
    constexpr qsizetype MAX_NAME_LENGTH = 31;
    std::vector<quint32> children;
    for(const NPackNode* child : folder.children)
    {
        NNode node;
        node.node = child;
        node.name = RestoreName(child->name);
        node.size = child->IsDirectory() ? 0 : NPackInput::GetSize(*child->item);
        if(node.name.size() > MAX_NAME_LENGTH)
        {
            ThrowUnsupported(child->item->path);
        }
        children.push_back(static_cast<quint32>(this->nodes.size()));
        this->nodes.push_back(node);
    }
    for(const quint32 index : std::vector<quint32>(children))
    {
        if(this->nodes[index].node->IsDirectory())
        {
            AddFolder(*this->nodes[index].node, index);
        }
    }
    // Shorter names come first, and the case does not matter.
    std::ranges::sort(children, {}, [this](quint32 index)
                      {
                          const QString& name = this->nodes[index].name;
                          return std::pair(name.size(), name.toUpper());
                      });
    this->nodes[parent].child = Link(children);
}

quint32 NCompoundBuilder::Link(std::span<const quint32> sorted)
{
    if(sorted.empty())
    {
        return NO_NODE;
    }
    const size_t middle = sorted.size() / 2;
    const quint32 top = sorted[middle];
    this->nodes[top].left = Link(sorted.first(middle));
    this->nodes[top].right = Link(sorted.subspan(middle + 1));
    return top;
}

quint32 NCompoundBuilder::AddChain(std::vector<quint32>& table, quint64 count)
{
    const quint32 first = static_cast<quint32>(table.size());
    for(quint64 index = 1; index < count; index++)
    {
        table.push_back(static_cast<quint32>(table.size()) + 1);
    }
    if(count > 0)
    {
        table.push_back(END_OF_CHAIN);
    }
    return count > 0 ? first : END_OF_CHAIN;
}

QByteArray NCompoundBuilder::MakeNode(const NNode& node, bool isRoot) const
{
    constexpr quint8 KIND_FOLDER = 1;
    constexpr quint8 KIND_STREAM = 2;
    constexpr quint8 KIND_ROOT = 5;
    constexpr quint8 BLACK = 1; // A balanced tree can have only black nodes for most readers.
    constexpr qsizetype NAME_SIZE = 64;
    const bool isFolder = !isRoot && node.node->IsDirectory();
    NByteBuilder builder;
    for(const QChar character : node.name)
    {
        builder.AddLe(static_cast<quint16>(character.unicode()));
    }
    builder.AddBytes(std::vector<quint8>(static_cast<size_t>(NAME_SIZE - node.name.size() * 2)));
    builder.AddLe(static_cast<quint16>((node.name.size() + 1) * 2));
    builder.AddU8(isRoot ? KIND_ROOT : isFolder ? KIND_FOLDER
                                                : KIND_STREAM);
    builder.AddU8(BLACK);
    builder.AddLe(node.left);
    builder.AddLe(node.right);
    builder.AddLe(node.child);
    builder.AddBytes(isRoot ? this->classId : NClassId{});
    builder.AddLe(quint32{ 0 }); // flags of the program
    builder.AddLe(quint64{ 0 }); // created
    builder.AddLe(isFolder ? NTimeEncoder::ToFileTime(node.node->item->modified) : quint64{ 0 });
    builder.AddLe(isFolder ? quint32{ 0 } : node.firstSector);
    builder.AddLe(node.size);
    const std::vector<quint8>& bytes = builder.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

void NCompoundBuilder::Write(NFileWriter& out)
{
    // First the places of everything. The table comes last in the file, because then its own size does not change the others.
    std::vector<quint32> table;
    std::vector<quint32> smallTable;
    quint64 totalSize = 0;
    for(NNode& node : this->nodes)
    {
        totalSize += node.size;
        if(totalSize > MAX_FILE_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        if(node.size > 0 && node.size < MAX_SMALL_SIZE)
        {
            node.firstSector = AddChain(smallTable, CountSectors(node.size, SMALL_SECTOR_SIZE));
        }
        else
        {
            node.firstSector = node.size == 0 ? END_OF_CHAIN : AddChain(table, CountSectors(node.size, SECTOR_SIZE));
        }
    }
    NNode& root = this->nodes.front();
    root.size = smallTable.size() * SMALL_SECTOR_SIZE;
    root.firstSector = AddChain(table, CountSectors(root.size, SECTOR_SIZE));
    const quint64 smallTableSectors = CountSectors(smallTable.size(), NUMBERS_PER_SECTOR);
    const quint32 smallTableStart = AddChain(table, smallTableSectors);
    const quint64 nodeSectors = CountSectors(this->nodes.size() * NODE_SIZE, SECTOR_SIZE);
    const quint32 nodeStart = AddChain(table, nodeSectors);

    const quint64 usedSectors = table.size();
    quint64 tableSectors = 0;
    quint64 listSectors = 0;
    bool isStable = false;
    while(!isStable)
    {
        const quint64 needed = CountSectors(usedSectors + tableSectors + listSectors, NUMBERS_PER_SECTOR);
        const quint64 neededLists = needed > HEADER_TABLE_COUNT ? CountSectors(needed - HEADER_TABLE_COUNT, NUMBERS_PER_SECTOR - 1) : 0;
        isStable = needed == tableSectors && neededLists == listSectors;
        tableSectors = needed;
        listSectors = neededLists;
    }
    std::vector<quint32> tablePlaces; // the header and then the lists
    for(quint64 index = 0; index < tableSectors; index++)
    {
        tablePlaces.push_back(static_cast<quint32>(table.size()));
        table.push_back(TABLE_SECTOR);
    }
    const quint32 listStart = static_cast<quint32>(table.size());
    table.insert(table.end(), listSectors, LIST_SECTOR);
    table.resize(tableSectors * NUMBERS_PER_SECTOR, FREE_SECTOR);
    tablePlaces.resize(std::max<quint64>(tablePlaces.size(), HEADER_TABLE_COUNT), FREE_SECTOR);

    NByteBuilder header;
    header.AddBytes(QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8));
    header.AddBytes(std::vector<quint8>(sizeof(NClassId)));
    header.AddLe(quint16{ 0x3E }); // version
    header.AddLe(quint16{ 3 });
    header.AddLe(quint16{ 0xFFFE }); // the order of the bytes
    header.AddLe(static_cast<quint16>(std::countr_zero(SECTOR_SIZE)));
    header.AddLe(static_cast<quint16>(std::countr_zero(SMALL_SECTOR_SIZE)));
    header.AddBytes(std::vector<quint8>(10));
    header.AddLe(static_cast<quint32>(tableSectors));
    header.AddLe(nodeStart);
    header.AddLe(quint32{ 0 });
    header.AddLe(static_cast<quint32>(MAX_SMALL_SIZE));
    header.AddLe(smallTableStart);
    header.AddLe(static_cast<quint32>(smallTableSectors));
    header.AddLe(listSectors > 0 ? listStart : END_OF_CHAIN);
    header.AddLe(static_cast<quint32>(listSectors));
    header.AddBytes(ToBytes({ tablePlaces.begin(), tablePlaces.begin() + static_cast<ptrdiff_t>(HEADER_TABLE_COUNT) }));
    out.Write(header.GetBytes());

    const auto pad = [&out](quint64 size)
    {
        out.Write(std::vector<quint8>((0 - out.GetPos()) % size));
    };
    for(const bool isSmall : { false, true })
    {
        for(const NNode& node : this->nodes)
        {
            const bool isStream = &node != &root && node.size > 0;
            if(isStream && (node.size < MAX_SMALL_SIZE) == isSmall)
            {
                this->input.Copy(*node.node->item, out);
                pad(isSmall ? SMALL_SECTOR_SIZE : SECTOR_SIZE);
            }
        }
    }
    pad(SECTOR_SIZE);
    smallTable.resize(smallTableSectors * NUMBERS_PER_SECTOR, FREE_SECTOR);
    out.Write(ToBytes(smallTable));
    for(const NNode& node : this->nodes)
    {
        out.Write(MakeNode(node, &node == &root));
    }
    pad(SECTOR_SIZE);
    out.Write(ToBytes(table));
    for(quint64 list = 0; list < listSectors; list++)
    {
        std::vector<quint32> sector(NUMBERS_PER_SECTOR, FREE_SECTOR);
        for(quint64 index = 0; index < NUMBERS_PER_SECTOR - 1; index++)
        {
            const quint64 place = HEADER_TABLE_COUNT + list * (NUMBERS_PER_SECTOR - 1) + index;
            sector[index] = place < tablePlaces.size() ? tablePlaces[place] : FREE_SECTOR;
        }
        sector.back() = list + 1 < listSectors ? static_cast<quint32>(listStart + list + 1) : END_OF_CHAIN;
        out.Write(ToBytes(sector));
    }
}

}
