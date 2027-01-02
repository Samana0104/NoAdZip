#include "NOldMacDisk.h"

#include <QHash>
#include <QSet>
#include <QtEndian>

#include "NByteParser.h"
#include "NJoinedSource.h"
#include "NMacFile.h"
#include "NMemorySource.h"
#include "NRunSource.h"
#include "NVolumeTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 RESOURCE_ID = 1ULL << 40; // added to the number of a file for its "._" file
constexpr quint64 ROOT = 2;

struct NFork
{
    quint64 size = 0;
    std::vector<NDataRun> runs;
};

// The tree of files, which both file systems fill
class NMacTree final
{
public:
    explicit NMacTree(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    void AddFolder(const quint64 parent, const quint64 id, const QByteArray& name, const quint32 modified)
    {
        NVolumeTree::NNode& node = this->tree.GetNode(id);
        node.entry.isDirectory = true;
        node.entry.modified = NMacFile::DecodeTime(modified);
        if(id != ROOT)
        {
            this->tree.AddName(parent, id, NMacFile::DecodeName(name));
        }
    }

    void AddFile(const quint64 parent, const quint64 id, const NMacFile& mac, NFork data, NFork resource)
    {
        NVolumeTree::NNode& node = this->tree.GetNode(id);
        node.entry.size = static_cast<qint64>(data.size);
        node.entry.modified = NMacFile::DecodeTime(mac.modified);
        node.open = [file = this->file, data = std::move(data)]
        {
            NSourcePtr source = OpenFork(file, data);
            return source;
        };
        const QString name = NMacFile::DecodeName(mac.name);
        this->tree.AddName(parent, id, name);
        if(resource.size == 0)
        {
            return;
        }
        const QByteArray head = mac.MakeResourceHead(static_cast<quint32>(resource.size));
        NVolumeTree::NNode& other = this->tree.GetNode(id + RESOURCE_ID);
        other.entry.size = head.size() + static_cast<qint64>(resource.size);
        other.entry.modified = NMacFile::DecodeTime(mac.modified);
        other.open = [file = this->file, head, resource = std::move(resource)]
        {
            std::vector<NStreamPart> parts;
            parts.push_back({ [head]
                              {
                                  NSourcePtr source = std::make_unique<NMemorySource>(head);
                                  return source;
                              },
                              static_cast<quint64>(head.size()), std::nullopt });
            parts.push_back({ [file, resource]
                              {
                                  NSourcePtr source = OpenFork(file, resource);
                                  return source;
                              },
                              resource.size, std::nullopt });
            NSourcePtr source = std::make_unique<NJoinedSource>(std::move(parts));
            return source;
        };
        this->tree.AddName(parent, id + RESOURCE_ID, NMacFile::GetResourcePath(name));
    }

    [[nodiscard]] NArchiveReaderPtr MakeReader()
    {
        auto reader = std::make_unique<NPackedReader>();
        this->tree.AddTo(*reader, ROOT);
        return reader;
    }

private:
    [[nodiscard]] static NSourcePtr OpenFork(const NFileReaderPtr& file, const NFork& fork)
    {
        std::vector<NDataRun> runs = fork.runs;
        NRunSource::Cut(runs, fork.size);
        NSourcePtr source = std::make_unique<NRunSource>(file, std::move(runs));
        return source;
    }

    NFileReaderPtr file;
    NVolumeTree tree;
};

// MFS: one list of all files, and a table with the next block of each block. The folders were only on the screen.
NArchiveReaderPtr OpenFlat(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 64;
    constexpr quint64 FIRST_BLOCK = 2;
    constexpr quint64 DIRECTORY_POS = 14;
    constexpr quint8 IS_USED = 0x80;
    NByteParser header(file->ReadBlock(NOldMacDisk::HEADER_OFFSET, HEADER_SIZE));
    header.Seek(DIRECTORY_POS);
    const quint64 listStart = header.ReadBe16() * NOldMacDisk::SECTOR_SIZE;
    const quint64 listSize = header.ReadBe16() * NOldMacDisk::SECTOR_SIZE;
    const quint64 blockCount = header.ReadBe16();
    const quint64 blockSize = header.ReadBe32();
    header.Skip(sizeof(quint32));
    const quint64 dataStart = header.ReadBe16() * NOldMacDisk::SECTOR_SIZE;
    if(blockSize == 0 || blockSize % NOldMacDisk::SECTOR_SIZE != 0 || dataStart + blockCount * blockSize > file->GetSize() + blockSize)
    {
        ThrowDamaged();
    }
    const QByteArray table = file->ReadBlock(NOldMacDisk::HEADER_OFFSET + HEADER_SIZE, (blockCount * 3 + 1) / 2);
    const auto readFork = [&](quint64 block, const quint64 size)
    {
        NFork fork;
        fork.size = size;
        for(quint64 found = 0; found < size; found += blockSize)
        {
            if(block < FIRST_BLOCK || block - FIRST_BLOCK >= blockCount)
            {
                ThrowDamaged();
            }
            const quint64 offset = dataStart + (block - FIRST_BLOCK) * blockSize;
            if(!fork.runs.empty() && *fork.runs.back().offset + fork.runs.back().size == offset)
            {
                fork.runs.back().size += blockSize;
            }
            else
            {
                fork.runs.push_back({ offset, blockSize });
            }
            // Items of 12 bits
            const qsizetype place = static_cast<qsizetype>((block - FIRST_BLOCK) * 3 / 2);
            const quint32 first = static_cast<quint8>(table[place]);
            const quint32 second = place + 1 < table.size() ? static_cast<quint8>(table[place + 1]) : 0;
            block = (block - FIRST_BLOCK) % 2 == 0 ? first << 4 | second >> 4 : (first & 0xF) << 8 | second;
        }
        return fork;
    };

    NMacTree tree(file);
    tree.AddFolder(0, ROOT, {}, 0);
    quint64 number = ROOT;
    for(quint64 sector = 0; sector < listSize; sector += NOldMacDisk::SECTOR_SIZE)
    {
        NByteParser list(file->ReadBlock(listStart + sector, NOldMacDisk::SECTOR_SIZE));
        constexpr quint64 ENTRY_SIZE = 51;
        while(list.GetLeft() >= ENTRY_SIZE && (list.ReadU8() & IS_USED) != 0)
        {
            NMacFile mac;
            list.Skip(1);
            mac.kind = list.ReadBytes(static_cast<quint64>(mac.kind.size()));
            mac.flags = list.ReadBe16();
            list.Skip(10); // the place in the window, and the number of the file
            const quint16 dataBlock = list.ReadBe16();
            const quint32 dataSize = list.ReadBe32();
            list.Skip(sizeof(quint32));
            const quint16 resourceBlock = list.ReadBe16();
            const quint32 resourceSize = list.ReadBe32();
            list.Skip(sizeof(quint32));
            mac.created = list.ReadBe32();
            mac.modified = list.ReadBe32();
            mac.name = list.ReadBytes(list.ReadU8());
            if(list.GetPos() % 2 != 0 && list.GetLeft() > 0)
            {
                list.Skip(1);
            }
            number++;
            tree.AddFile(ROOT, number, mac, readFork(dataBlock, dataSize), readFork(resourceBlock, resourceSize));
        }
    }
    NArchiveReaderPtr reader = tree.MakeReader();
    return reader;
}

// HFS: two trees, one with the files and folders, and one with the places of files in many pieces
class NHfsDisk final
{
public:
    explicit NHfsDisk(const NFileReaderPtr& file)
        : file(file)
        , tree(file)
    {
    }

    NArchiveReaderPtr Open()
    {
        constexpr quint64 HEADER_SIZE = 162;
        constexpr quint64 SIZE_POS = 20;
        constexpr quint64 START_POS = 28;
        constexpr quint64 TREES_POS = 130;
        constexpr quint32 EXTENTS_FILE = 3;
        constexpr quint32 CATALOG_FILE = 4;
        NByteParser header(this->file->ReadBlock(NOldMacDisk::HEADER_OFFSET, HEADER_SIZE));
        header.Seek(SIZE_POS);
        this->blockSize = header.ReadBe32();
        header.Seek(START_POS);
        this->dataStart = header.ReadBe16() * NOldMacDisk::SECTOR_SIZE;
        if(this->blockSize == 0 || this->blockSize % NOldMacDisk::SECTOR_SIZE != 0)
        {
            ThrowDamaged();
        }
        header.Seek(TREES_POS);
        const quint32 extentsSize = header.ReadBe32();
        const QByteArray extents = header.ReadBytes(EXTENTS_SIZE);
        const quint32 catalogSize = header.ReadBe32();
        const QByteArray catalog = header.ReadBytes(EXTENTS_SIZE);
        ReadTree(ReadFork(EXTENTS_FILE, DATA_FORK, extentsSize, extents), [this](NByteParser key, NByteParser record)
                 {
                     const quint8 fork = key.ReadU8();
                     const quint32 id = key.ReadBe32();
                     const quint16 start = key.ReadBe16();
                     this->moreExtents.insert(GetKey(id, fork, start), record.ReadBytes(EXTENTS_SIZE));
                 });
        this->tree.AddFolder(0, ROOT, {}, 0);
        ReadTree(ReadFork(CATALOG_FILE, DATA_FORK, catalogSize, catalog), [this](const NByteParser& key, const NByteParser& record)
                 {
                     ReadRecord(key, record);
                 });
        NArchiveReaderPtr reader = this->tree.MakeReader();
        return reader;
    }

private:
    static constexpr quint64 EXTENTS_SIZE = 12;
    static constexpr quint8 DATA_FORK = 0;
    static constexpr quint8 RESOURCE_FORK = 0xFF;
    using NVisit = std::function<void(NByteParser key, NByteParser record)>;

    [[nodiscard]] static quint64 GetKey(const quint32 id, const quint8 fork, const quint32 start)
    {
        return quint64{ id } << 32 | quint64{ fork } << 16 | start;
    }

    [[nodiscard]] NFork ReadFork(const quint32 id, const quint8 kind, const quint64 size, QByteArray extents) const
    {
        NFork fork;
        fork.size = size;
        quint64 blocks = 0;
        while(blocks * this->blockSize < size)
        {
            NByteParser parser(extents);
            const quint64 before = blocks;
            while(parser.GetLeft() > 0)
            {
                const quint64 start = parser.ReadBe16();
                const quint64 count = parser.ReadBe16();
                if(count > 0)
                {
                    fork.runs.push_back({ this->dataStart + start * this->blockSize, count * this->blockSize });
                    blocks += count;
                }
            }
            if(blocks * this->blockSize >= size)
            {
                break;
            }
            extents = this->moreExtents.value(GetKey(id, kind, static_cast<quint32>(blocks)));
            if(blocks == before || extents.isEmpty())
            {
                ThrowDamaged();
            }
        }
        return fork;
    }

    // Shows all records of the leaves, which are linked from the first to the last.
    void ReadTree(const NFork& fork, const NVisit& visit) const
    {
        constexpr quint64 NODE_SIZE = 512;
        constexpr quint64 FIRST_LEAF_POS = 24;
        constexpr quint64 COUNT_POS = 10;
        constexpr quint64 MAX_TREE = 256ULL * 1024 * 1024;
        if(fork.size < NODE_SIZE)
        {
            return;
        }
        const QByteArray nodes = NRunSource::ReadAll(this->file, fork.runs, MAX_TREE);
        NByteParser header(nodes);
        header.Seek(FIRST_LEAF_POS);
        quint64 number = header.ReadBe32();
        for(quint64 count = 0; number != 0; count++)
        {
            if(count * NODE_SIZE > static_cast<quint64>(nodes.size()) || (number + 1) * NODE_SIZE > static_cast<quint64>(nodes.size()))
            {
                ThrowDamaged();
            }
            const QByteArray node = nodes.sliced(static_cast<qsizetype>(number * NODE_SIZE), NODE_SIZE);
            number = qFromBigEndian<quint32>(node.constData());
            const qsizetype records = qFromBigEndian<quint16>(node.constData() + COUNT_POS);
            if((records + 1) * 2 > node.size())
            {
                ThrowDamaged();
            }
            for(qsizetype index = 0; index < records; index++)
            {
                const qsizetype start = qFromBigEndian<quint16>(node.constData() + node.size() - 2 * (index + 1));
                const qsizetype end = qFromBigEndian<quint16>(node.constData() + node.size() - 2 * (index + 2));
                if(start >= end || end > node.size())
                {
                    ThrowDamaged();
                }
                const QByteArray record = node.sliced(start, end - start);
                const qsizetype keySize = static_cast<quint8>(record[0]);
                const qsizetype dataStart = (keySize + 2) / 2 * 2;
                if(keySize == 0)
                {
                    continue; // deleted
                }
                if(dataStart > record.size())
                {
                    ThrowDamaged();
                }
                visit(NByteParser(record.sliced(1, keySize)), NByteParser(record.sliced(dataStart)));
            }
        }
    }

    void ReadRecord(NByteParser key, NByteParser record)
    {
        constexpr quint8 FOLDER = 1;
        constexpr quint8 FILE = 2;
        key.Skip(1);
        const quint32 parent = key.ReadBe32();
        NMacFile mac;
        mac.name = key.ReadBytes(key.ReadU8());
        const quint8 kind = record.ReadU8();
        record.Skip(1);
        if(kind == FOLDER)
        {
            record.Skip(2 * sizeof(quint16));
            const quint32 id = record.ReadBe32();
            record.Skip(sizeof(quint32));
            this->tree.AddFolder(parent, id, mac.name, record.ReadBe32());
        }
        else if(kind == FILE)
        {
            constexpr quint64 ID_POS = 20;
            constexpr quint64 EXTENTS_POS = 74;
            record.Skip(2);
            mac.kind = record.ReadBytes(static_cast<quint64>(mac.kind.size()));
            mac.flags = record.ReadBe16();
            record.Seek(ID_POS);
            const quint32 id = record.ReadBe32();
            record.Skip(sizeof(quint16));
            const quint32 dataSize = record.ReadBe32();
            record.Skip(sizeof(quint32) + sizeof(quint16));
            const quint32 resourceSize = record.ReadBe32();
            record.Skip(sizeof(quint32));
            mac.created = record.ReadBe32();
            mac.modified = record.ReadBe32();
            record.Seek(EXTENTS_POS);
            const QByteArray dataExtents = record.ReadBytes(EXTENTS_SIZE);
            const QByteArray resourceExtents = record.ReadBytes(EXTENTS_SIZE);
            this->tree.AddFile(parent, id, mac, ReadFork(id, DATA_FORK, dataSize, dataExtents), ReadFork(id, RESOURCE_FORK, resourceSize, resourceExtents));
        }
    }

    NFileReaderPtr file;
    NMacTree tree;
    quint64 blockSize = 0;
    quint64 dataStart = 0;
    QHash<quint64, QByteArray> moreExtents;
};

[[nodiscard]] quint16 ReadMark(const NFileReader& file)
{
    const QByteArray mark = file.Peek(NOldMacDisk::HEADER_OFFSET, sizeof(quint16));
    return mark.size() == sizeof(quint16) ? qFromBigEndian<quint16>(mark.constData()) : 0;
}

}

bool NOldMacDisk::IsMatch(const NFileReader& file)
{
    // The mark is short, so the size of a block has to make sense too.
    constexpr quint64 SIZE_POS = 20;
    const quint16 mark = ReadMark(file);
    const QByteArray size = file.Peek(HEADER_OFFSET + SIZE_POS, sizeof(quint32));
    bool isMatch = (mark == MFS_MARK || mark == HFS_MARK) && size.size() == sizeof(quint32);
    if(isMatch)
    {
        const quint32 blockSize = qFromBigEndian<quint32>(size.constData());
        isMatch = blockSize != 0 && blockSize % SECTOR_SIZE == 0 && blockSize <= file.GetSize();
    }
    return isMatch;
}

NArchiveReaderPtr NOldMacDisk::Open(const NFileReaderPtr& file)
{
    NArchiveReaderPtr reader = ReadMark(*file) == MFS_MARK ? OpenFlat(file) : NHfsDisk(file).Open();
    return reader;
}

}
