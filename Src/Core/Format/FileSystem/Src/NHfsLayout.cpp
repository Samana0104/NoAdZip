#include "NHfsLayout.h"

#include "NArchiveError.h"
#include "NHfsTree.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 BLOCK_SIZE = 4096;
constexpr quint64 HEADER_OFFSET = 1024; // from the start, and for the copy from the end
constexpr quint32 ROOT_PARENT = 1;
constexpr quint32 ROOT = 2;
constexpr quint32 FIRST_ID = 16;

[[nodiscard]] quint32 ToAppleTime(const QDateTime& time)
{
    constexpr qint64 SECONDS_1904_TO_1970 = 2082844800;
    const qint64 seconds = NTimeEncoder::ToUnix(time) + SECONDS_1904_TO_1970;
    return static_cast<quint32>(std::clamp<qint64>(seconds, 0, std::numeric_limits<quint32>::max()));
}

[[nodiscard]] std::vector<quint8> MakeKey(quint32 parent, const QString& name)
{
    NByteBuilder key;
    key.AddBe(static_cast<quint16>(sizeof(quint32) + sizeof(quint16) + static_cast<size_t>(name.size()) * sizeof(quint16)));
    key.AddBe(parent);
    key.AddBe(static_cast<quint16>(name.size()));
    for(const QChar letter : name)
    {
        key.AddBe(static_cast<quint16>(letter.unicode()));
    }
    const std::vector<quint8> bytes = key.GetBytes();
    return bytes;
}

}

NHfsLayout::NHfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size)
    : tree(items)
    , volumeName(GetDiskName(volumeName))
    , forks(tree.GetNodes().size())
    , now(ToAppleTime(QDateTime::currentDateTimeUtc()))
{
    constexpr quint32 EXTENTS_NODE_SIZE = 4096;
    constexpr quint16 EXTENTS_KEY_SIZE = 10;
    constexpr quint32 CATALOG_NODE_SIZE = 8192;
    constexpr quint32 LARGE_CATALOG_NODE_SIZE = 32768;
    constexpr size_t MANY_FILES = 400000; // too many for the header of a tree with small nodes
    constexpr quint64 FREE_SHARE = 32;    // one of so many blocks stays free
    constexpr quint64 MIN_FREE_BLOCKS = 16;
    const std::vector<std::unique_ptr<NPackNode>>& nodes = this->tree.GetNodes();
    const quint32 nodeSize = nodes.size() > MANY_FILES ? LARGE_CATALOG_NODE_SIZE : CATALOG_NODE_SIZE;
    const QByteArray extentsFile = NHfsTree(EXTENTS_NODE_SIZE, EXTENTS_KEY_SIZE, false).Finish();
    // The places of the files do not change the size of the catalog.
    const quint64 catalogSize = static_cast<quint64>(MakeCatalog(nodeSize).size());

    quint64 needed = 2; // for the headers at the start and at the end
    for(const std::unique_ptr<NPackNode>& node : nodes)
    {
        const quint64 fileSize = node->IsDirectory() ? 0 : node->item->IsLink() ? static_cast<quint64>(node->item->linkTarget.toUtf8().size())
                                                                                : node->item->size;
        this->forks[node->index].size = fileSize;
        needed += (fileSize + BLOCK_SIZE - 1) / BLOCK_SIZE;
    }
    needed += (static_cast<quint64>(extentsFile.size()) + catalogSize) / BLOCK_SIZE;
    needed += needed / FREE_SHARE + MIN_FREE_BLOCKS;
    constexpr quint64 BITS_PER_BLOCK = BLOCK_SIZE * 8;
    const quint64 total = std::max(needed + needed / BITS_PER_BLOCK + 2, size / BLOCK_SIZE);
    if(total > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->blockCount = static_cast<quint32>(total);

    this->nextBlock = 1;
    this->bitmap = Allocate((total + BITS_PER_BLOCK - 1) / BITS_PER_BLOCK * BLOCK_SIZE);
    this->extents = Allocate(static_cast<quint64>(extentsFile.size()));
    this->catalog = Allocate(catalogSize);
    for(NFork& fork : this->forks)
    {
        fork = Allocate(fork.size);
    }

    const std::vector<quint8> header = MakeHeader(this->nextBlock + 1);
    this->layout.AddZeros(HEADER_OFFSET);
    this->layout.AddData(header);
    this->layout.Align(BLOCK_SIZE);
    this->layout.AddData(MakeBitmap(this->nextBlock));
    this->layout.AddData(extentsFile);
    this->layout.AddData(MakeCatalog(nodeSize));
    for(const std::unique_ptr<NPackNode>& node : nodes)
    {
        if(node->IsDirectory())
        {
            continue;
        }
        if(node->item->IsLink())
        {
            this->layout.AddData(node->item->linkTarget.toUtf8());
        }
        else
        {
            this->layout.AddFile(*node->item);
        }
        this->layout.Align(BLOCK_SIZE);
    }
    this->layout.AddZeros(total * BLOCK_SIZE - HEADER_OFFSET - this->layout.GetSize());
    this->layout.AddData(header);
    this->layout.Align(BLOCK_SIZE);
}

const NPackLayout& NHfsLayout::GetLayout() const
{
    return this->layout;
}

NHfsLayout::NFork NHfsLayout::Allocate(quint64 size)
{
    const NFork fork{ size, size == 0 ? 0 : this->nextBlock, static_cast<quint32>((size + BLOCK_SIZE - 1) / BLOCK_SIZE) };
    this->nextBlock += fork.blockCount;
    return fork;
}

void NHfsLayout::AddFork(NByteBuilder& builder, const NFork& fork)
{
    constexpr qsizetype OTHER_EXTENTS_SIZE = 7 * 2 * sizeof(quint32);
    builder.AddBe(fork.size);
    builder.AddBe(quint32{ 0 }); // how much it grows at once
    builder.AddBe(fork.blockCount);
    builder.AddBe(fork.start);
    builder.AddBe(fork.blockCount);
    builder.AddBytes(QByteArray(OTHER_EXTENTS_SIZE, '\0'));
}

QString NHfsLayout::GetDiskName(const QString& name)
{
    constexpr qsizetype MAX_NAME_SIZE = 255;
    // macOS shows a slash where the file system has a colon.
    const QString diskName = QString(name).replace(QLatin1Char(':'), QLatin1Char('/')).normalized(QString::NormalizationForm_D);
    if(diskName.size() > MAX_NAME_SIZE)
    {
        ThrowUnsupported(name);
    }
    return diskName;
}

quint32 NHfsLayout::GetId(const NPackNode& node)
{
    return node.parent ? FIRST_ID + static_cast<quint32>(node.index) - 1 : ROOT;
}

std::vector<quint8> NHfsLayout::MakeRecord(const NPackNode& node) const
{
    constexpr quint16 KIND_FOLDER = 1;
    constexpr quint16 KIND_FILE = 2;
    constexpr quint16 HAS_THREAD = 0x02;
    constexpr quint16 HAS_FOLDER_COUNT = 0x10;
    constexpr quint16 MODE_FOLDER = 040755;
    constexpr quint16 MODE_PROGRAM = 0100755;
    constexpr quint16 MODE_FILE = 0100644;
    constexpr quint16 MODE_LINK = 0120755;
    constexpr qsizetype FINDER_SIZE = 32;
    const bool isFolder = node.IsDirectory();
    const bool isLink = !isFolder && node.item->IsLink();
    const quint32 time = node.item && node.item->modified.isValid() ? ToAppleTime(node.item->modified) : this->now;
    const quint16 mode = isFolder ? MODE_FOLDER : isLink                ? MODE_LINK
                                              : node.item->isExecutable ? MODE_PROGRAM
                                                                        : MODE_FILE;
    NByteBuilder record;
    record.AddBe(isFolder ? KIND_FOLDER : KIND_FILE);
    record.AddBe(isFolder ? HAS_FOLDER_COUNT : HAS_THREAD);
    record.AddBe(static_cast<quint32>(node.children.size()));
    record.AddBe(GetId(node));
    record.AddBe(time); // made
    record.AddBe(time); // changed
    record.AddBe(time); // changed or renamed
    record.AddBe(time); // read
    record.AddBe(quint32{ 0 });
    record.AddBe(quint32{ 0 }); // owner
    record.AddBe(quint32{ 0 }); // group
    record.AddBe(quint16{ 0 });
    record.AddBe(mode);
    record.AddBe(quint32{ isLink });
    const QByteArray finder = isLink ? QByteArrayLiteral("slnkrhap") : QByteArray();
    record.AddBytes(finder.leftJustified(FINDER_SIZE, '\0'));
    record.AddBe(quint32{ 0 });
    if(isFolder)
    {
        record.AddBe(static_cast<quint32>(std::ranges::count_if(node.children, &NPackNode::IsDirectory)));
    }
    else
    {
        record.AddBe(quint32{ 0 });
        AddFork(record, this->forks[node.index]);
        AddFork(record, {}); // the resources
    }
    const std::vector<quint8> bytes = record.GetBytes();
    return bytes;
}

QByteArray NHfsLayout::MakeCatalog(quint32 nodeSize) const
{
    constexpr quint16 KIND_FOLDER_THREAD = 3;
    constexpr quint16 KIND_FILE_THREAD = 4;
    constexpr quint16 MAX_KEY_SIZE = 516;
    NHfsTree catalog(nodeSize, MAX_KEY_SIZE, true);
    catalog.Add(MakeKey(ROOT_PARENT, this->volumeName), MakeRecord(this->tree.GetRoot()));
    // The nodes are in the order of their numbers, and each comes with its children.
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        const QString name = node->parent ? GetDiskName(node->name) : this->volumeName;
        const std::vector<quint8> parentKey = MakeKey(node->parent ? GetId(*node->parent) : ROOT_PARENT, name);
        NByteBuilder thread; // leads from the number to the name
        thread.AddBe(node->IsDirectory() ? KIND_FOLDER_THREAD : KIND_FILE_THREAD);
        thread.AddBe(quint16{ 0 });
        thread.AddBytes(std::span(parentKey).subspan(sizeof(quint16)));
        catalog.Add(MakeKey(GetId(*node), {}), thread.GetBytes());
        std::map<QString, const NPackNode*> children;
        for(const NPackNode* child : node->children)
        {
            if(!children.emplace(GetDiskName(child->name), child).second)
            {
                ThrowUnsupported(child->name); // two spellings of one name
            }
        }
        for(const auto& [childName, child] : children)
        {
            catalog.Add(MakeKey(GetId(*node), childName), MakeRecord(*child));
        }
    }
    const QByteArray file = catalog.Finish();
    return file;
}

QByteArray NHfsLayout::MakeBitmap(quint32 usedBlocks) const
{
    QByteArray map(static_cast<qsizetype>(this->bitmap.size), '\0');
    const auto use = [&map](quint32 block)
    {
        map[block / 8] = static_cast<char>(static_cast<quint8>(map.at(block / 8)) | 0x80 >> block % 8);
    };
    for(quint32 block = 0; block < usedBlocks; block++)
    {
        use(block);
    }
    use(this->blockCount - 1);
    return map;
}

std::vector<quint8> NHfsLayout::MakeHeader(quint32 usedBlocks) const
{
    constexpr quint16 VERSION = 5;
    constexpr quint32 IS_UNMOUNTED = 0x100;
    constexpr qsizetype FINDER_SIZE = 32;
    const std::vector<std::unique_ptr<NPackNode>>& nodes = this->tree.GetNodes();
    const quint32 folderCount = static_cast<quint32>(std::ranges::count_if(nodes, [](const std::unique_ptr<NPackNode>& node)
                                                                           {
                                                                               return node->IsDirectory();
                                                                           }));
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("HX"));
    header.AddBe(VERSION);
    header.AddBe(IS_UNMOUNTED);
    header.AddBytes(QByteArrayLiteral("10.0"));
    header.AddBe(quint32{ 0 }); // no journal
    header.AddBe(this->now);
    header.AddBe(this->now);
    header.AddBe(quint32{ 0 });
    header.AddBe(this->now);
    header.AddBe(static_cast<quint32>(nodes.size()) - folderCount);
    header.AddBe(folderCount - 1); // without the top folder
    header.AddBe(BLOCK_SIZE);
    header.AddBe(this->blockCount);
    header.AddBe(this->blockCount - usedBlocks);
    header.AddBe(this->nextBlock);
    header.AddBe(BLOCK_SIZE); // how much files grow at once
    header.AddBe(BLOCK_SIZE);
    header.AddBe(FIRST_ID + static_cast<quint32>(nodes.size()) - 1);
    header.AddBe(quint32{ 0 });
    header.AddBe(quint64{ 1 }); // the encodings of the names: only one
    header.AddBytes(QByteArray(FINDER_SIZE, '\0'));
    AddFork(header, this->bitmap);
    AddFork(header, this->extents);
    AddFork(header, this->catalog);
    AddFork(header, {}); // no attributes
    AddFork(header, {}); // nothing to start from
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}
