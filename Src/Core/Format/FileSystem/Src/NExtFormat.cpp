#include "NExtFormat.h"

#include <QHash>
#include <QSet>
#include <QStringBuilder>
#include <QtEndian>

#include "NByteParser.h"
#include "NEntrySource.h"
#include "NExtJournal.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NSparseSource.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER = 1024;
constexpr quint32 ROOT = 2;
constexpr quint32 JOURNAL = 8;
constexpr quint32 EXTENTS = 0x80000;
constexpr quint32 FILE_TYPE = 0x2;
constexpr quint32 NEEDS_REPLAY = 0x4;
constexpr quint32 LONG_BLOCKS = 0x80;
constexpr quint32 SUPPORTED = FILE_TYPE | NEEDS_REPLAY | 0x40 | LONG_BLOCKS | 0x200 | 0x2000; // extents, flex_bg, checksum seed
constexpr quint32 MAX_ENTRIES = 10000000;                                                     // a disk with a system on it can have millions
constexpr qint64 MAX_PATH_TEXT = 2LL * 1024 * 1024 * 1024;                                       // characters of all paths together
constexpr quint32 MAX_NODES = 2000000;                                                        // pieces and tables of one file
constexpr quint64 MAX_DIRECTORY_BLOCKS = 20000000;
constexpr quint64 INODE_HEAD_SIZE = 128;

struct NLayout
{
    std::vector<NExtent> extents;
    std::vector<NSparsePiece> pieces;
    quint64 stored = 0;
    quint64 size = 0;
    quint32 nodes = 0;
};

// The file system. Safe to use from several threads.
class NExtVolume final
{
public:
    explicit NExtVolume(NFileReaderPtr newFile)
        : file(std::move(newFile))
    {
        Load();
        if(this->features & NEEDS_REPLAY)
        {
            this->file = NExtJournal::Replay(this->file, FindJournal(), this->unit);
            Load();
        }
    }

    // Returns the position of the inode.
    [[nodiscard]] quint64 FindInode(quint32 number) const
    {
        if(!number || number > this->inodes)
        {
            ThrowDamaged();
        }
        const quint64 group = (number - 1) / this->perGroup;
        const quint64 index = (number - 1) % this->perGroup;
        NByteParser descriptor(this->descriptors.sliced(static_cast<qsizetype>(group * this->descriptorSize), this->descriptorSize));
        descriptor.Seek(8);
        quint64 table = descriptor.ReadLe32();
        if(this->features & LONG_BLOCKS)
        {
            descriptor.Seek(40);
            table |= quint64{ descriptor.ReadLe32() } << 32;
        }
        const quint64 offset = Offset(table) + index * this->inodeSize;
        return offset;
    }

    // Finds the data of a file, a directory or a long link.
    [[nodiscard]] NLayout ReadLayout(const QByteArray& head) const
    {
        NByteParser inode(head);
        const NUnixMode mode(inode.ReadLe16());
        NLayout layout;
        layout.size = ReadSize(head);
        if(layout.size > (2ULL << 40))
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        inode.Seek(32);
        const quint32 flags = inode.ReadLe32();
        if(flags & (0x800U | 0x10000000U | 0x4U))
        {
            ThrowUnsupported(QStringLiteral("EXT encrypted/inline/compressed inode"));
        }
        inode.Seek(40);
        const QByteArray data = inode.ReadBytes(60);
        if(mode.IsSymLink() && (!layout.size || layout.size > this->unit))
        {
            ThrowDamaged();
        }
        if(flags & EXTENTS)
        {
            Extents(layout, data, -1);
        }
        else
        {
            NByteParser pointers(data);
            for(quint64 i = 0; i < 12; ++i)
            {
                Classic(layout, i, pointers.ReadLe32(), 0);
            }
            quint64 logical = 12;
            quint64 stride = 1;
            for(int level = 1; level <= 3; ++level)
            {
                Classic(layout, logical, pointers.ReadLe32(), level);
                stride *= this->unit / 4;
                logical += stride;
            }
            if(layout.size > logical * this->unit)
            {
                ThrowDamaged();
            }
        }
        return layout;
    }

    [[nodiscard]] static quint64 ReadSize(const QByteArray& head)
    {
        NByteParser inode(head);
        const NUnixMode mode(inode.ReadLe16());
        inode.Seek(4);
        quint64 size = inode.ReadLe32();
        if(mode.IsFile())
        {
            inode.Seek(108);
            size |= quint64{ inode.ReadLe32() } << 32;
        }
        return size;
    }

    [[nodiscard]] const NFileReaderPtr& GetFile() const
    {
        return this->file;
    }

    [[nodiscard]] quint64 GetUnit() const
    {
        return this->unit;
    }

    [[nodiscard]] bool HasFileTypes() const
    {
        return (this->features & FILE_TYPE) != 0;
    }

private:
    void Load()
    {
        const QByteArray super = this->file->ReadBlock(SUPER, 1024);
        NByteParser header(super);
        this->inodes = header.ReadLe32();
        this->blocks = header.ReadLe32();
        header.Seek(20);
        const quint64 first = header.ReadLe32();
        const quint32 shift = header.ReadLe32();
        header.Seek(40);
        this->perGroup = header.ReadLe32();
        header.Seek(76);
        const quint32 revision = header.ReadLe32();
        header.Seek(88);
        this->inodeSize = revision ? header.ReadLe16() : 128;
        header.Seek(96);
        this->features = header.ReadLe32();
        const quint32 readOnly = header.ReadLe32();
        if((this->features & ~SUPPORTED) || (readOnly & 0x200) || shift > 5)
        {
            ThrowUnsupported(QStringLiteral("EXT features"));
        }
        this->unit = 1024ULL << shift;
        this->descriptorSize = 32;
        if(this->features & LONG_BLOCKS)
        {
            header.Seek(254);
            this->descriptorSize = header.ReadLe16();
            header.Seek(336);
            this->blocks |= quint64{ header.ReadLe32() } << 32;
            if(this->descriptorSize < 64)
            {
                ThrowDamaged();
            }
        }
        if(first != (shift == 0 ? 1U : 0U) || !this->perGroup || this->inodeSize < 128 || this->inodeSize > this->unit ||
           !std::has_single_bit(this->inodeSize) || this->descriptorSize > this->unit || this->blocks > this->file->GetSize() / this->unit)
        {
            ThrowDamaged();
        }
        const quint64 groups = (quint64{ this->inodes } + this->perGroup - 1) / this->perGroup;
        this->descriptors = this->file->ReadBlock((first + 1) * this->unit, groups * this->descriptorSize);
    }

    [[nodiscard]] std::vector<quint64> FindJournal() const
    {
        const NLayout layout = ReadLayout(this->file->ReadBlock(FindInode(JOURNAL), INODE_HEAD_SIZE));
        if(layout.size != layout.stored)
        {
            ThrowDamaged();
        }
        std::vector<quint64> journalBlocks;
        for(const NExtent& extent : layout.extents)
        {
            for(quint64 offset = 0; offset < extent.size; offset += this->unit)
            {
                journalBlocks.push_back((extent.offset + offset) / this->unit);
            }
        }
        return journalBlocks;
    }

    [[nodiscard]] quint64 Offset(quint64 block) const
    {
        if(!block || block >= this->blocks)
        {
            ThrowDamaged();
        }
        return block * this->unit;
    }

    void Add(NLayout& layout, quint64 logical, quint64 physical, quint64 count) const
    {
        if(logical * this->unit >= layout.size)
        {
            return; // preallocated beyond EOF
        }
        const quint64 offset = Offset(physical);
        const quint64 pos = logical * this->unit;
        const quint64 bytes = std::min(this->unit * count, layout.size - pos);
        if(!count || count > this->blocks - physical)
        {
            ThrowDamaged();
        }
        if(!layout.pieces.empty())
        {
            NSparsePiece& previous = layout.pieces.back();
            NExtent& extent = layout.extents.back();
            if(pos < previous.offset + previous.size)
            {
                ThrowDamaged();
            }
            if(pos == previous.offset + previous.size && offset == extent.offset + extent.size)
            {
                previous.size += bytes;
                extent.size += bytes;
                layout.stored += bytes;
                return;
            }
        }
        if(++layout.nodes > MAX_NODES)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        layout.pieces.push_back({ pos, bytes });
        layout.extents.push_back({ offset, bytes });
        layout.stored += bytes;
    }

    // Classic direct, single, double and triple indirect pointers. A zero skips the whole subtree.
    void Classic(NLayout& layout, quint64 logical, quint64 block, int depth) const
    {
        if(!block || logical * this->unit >= layout.size)
        {
            return;
        }
        if(!depth)
        {
            Add(layout, logical, block, 1);
            return;
        }
        const quint64 count = this->unit / 4;
        const quint64 stride = depth == 1 ? 1 : depth == 2 ? count
                                                           : count * count;
        NByteParser table(ReadNode(layout, block));
        for(quint64 i = 0; i < count && logical * this->unit < layout.size; ++i)
        {
            Classic(layout, logical, table.ReadLe32(), depth - 1);
            logical += stride;
        }
    }

    QByteArray ReadNode(NLayout& layout, quint64 block) const
    {
        if(++layout.nodes > MAX_NODES)
        {
            ThrowDamaged();
        }
        const QByteArray bytes = this->file->ReadBlock(Offset(block), this->unit);
        return bytes;
    }

    void Extents(NLayout& layout, const QByteArray& bytes, int expectedDepth) const
    {
        NByteParser node(bytes);
        if(node.ReadLe16() != 0xF30A)
        {
            ThrowDamaged();
        }
        const quint16 count = node.ReadLe16();
        const quint16 capacity = node.ReadLe16();
        const int depth = node.ReadLe16();
        node.Skip(4);
        if(count > capacity || capacity * 12U > node.GetLeft() || depth > 5 || (expectedDepth >= 0 && depth != expectedDepth))
        {
            ThrowDamaged();
        }
        for(int i = 0; i < count; ++i)
        {
            const quint32 logical = node.ReadLe32();
            if(depth)
            {
                quint64 child = node.ReadLe32();
                child |= quint64{ node.ReadLe16() } << 32;
                node.Skip(2);
                Extents(layout, ReadNode(layout, child), depth - 1);
            }
            else
            {
                const quint16 length = node.ReadLe16();
                quint64 physical = quint64{ node.ReadLe16() } << 32;
                physical |= node.ReadLe32();
                if(length <= 32768) // larger lengths describe unwritten (zero) blocks
                {
                    Add(layout, logical, physical, length);
                }
            }
        }
    }

    NFileReaderPtr file;
    QByteArray descriptors; // of all groups
    quint64 unit = 0;
    quint64 blocks = 0;
    quint32 inodes = 0;
    quint32 features = 0;
    quint32 perGroup = 0;
    quint16 inodeSize = 0;
    quint16 descriptorSize = 0;
};

// Lists all files when it is made. Where their data is gets read only for extracting, because a disk can have millions of files.
class NExtReader final : public NArchiveReader
{
public:
    explicit NExtReader(NFileReaderPtr file)
        : volume(std::move(file))
    {
        Visit(ROOT, {}, 0);
        this->directories = {};
        this->linkedFiles = {};
        this->inodeCache = {};
    }

    [[nodiscard]] size_t GetGroupCount() const override
    {
        return this->files.size();
    }

    void ReadGroup(size_t group, NEntrySink& sink) const override
    {
        const NFile& file = this->files[group];
        const NLayout layout = this->volume.ReadLayout(this->volume.GetFile()->ReadBlock(this->volume.FindInode(file.inode), INODE_HEAD_SIZE));
        NFileSource stored(this->volume.GetFile(), layout.extents);
        NEntrySource data(stored, layout.stored, std::nullopt);
        if(layout.stored == layout.size)
        {
            sink.WriteEntry(file.entry, data);
        }
        else
        {
            NSparseSource sparse(data, layout.pieces, layout.size);
            sink.WriteEntry(file.entry, sparse);
        }
    }

private:
    struct NFile
    {
        qsizetype entry;
        quint32 inode;
    };

    // Inodes of files in one folder are close together, so this reads many at once.
    [[nodiscard]] QByteArray ReadInode(quint32 number)
    {
        constexpr quint64 CHUNK_SIZE = 64 * 1024;
        constexpr qsizetype MAX_CHUNKS = 256;
        const quint64 offset = this->volume.FindInode(number);
        const quint64 chunk = offset / CHUNK_SIZE;
        if(!this->inodeCache.contains(chunk))
        {
            if(this->inodeCache.size() >= MAX_CHUNKS)
            {
                this->inodeCache.clear();
            }
            this->inodeCache.insert(chunk, this->volume.GetFile()->Peek(chunk * CHUNK_SIZE, CHUNK_SIZE));
        }
        const QByteArray head = this->inodeCache.value(chunk).mid(static_cast<qsizetype>(offset % CHUNK_SIZE), INODE_HEAD_SIZE);
        if(head.size() != INODE_HEAD_SIZE)
        {
            ThrowDamaged();
        }
        return head;
    }

    void ReadDirectory(const NLayout& layout, const QString& prefix, int depth)
    {
        const quint64 unit = this->volume.GetUnit();
        if(layout.size != layout.stored || layout.size % unit)
        {
            ThrowDamaged();
        }
        for(const NExtent& extent : layout.extents)
        {
            for(quint64 pos = 0; pos < extent.size; pos += unit)
            {
                if(++this->directoryBlocks > MAX_DIRECTORY_BLOCKS)
                {
                    throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                }
                ReadNames(this->volume.GetFile()->ReadBlock(extent.offset + pos, unit), prefix, depth);
            }
        }
    }

    void ReadNames(const QByteArray& block, const QString& prefix, int depth)
    {
        NByteParser dir(block);
        while(dir.GetLeft())
        {
            const quint64 start = dir.GetPos();
            const quint32 number = dir.ReadLe32();
            const quint16 length = dir.ReadLe16();
            const quint16 names = dir.ReadLe16();
            const quint16 nameSize = this->volume.HasFileTypes() ? names & 255 : names;
            if(length < 8 || length % 4 || length > static_cast<quint64>(block.size()) - start || nameSize > length - 8)
            {
                ThrowDamaged();
            }
            if(number)
            {
                // A backslash is a normal letter on Linux. systemd uses it a lot.
                const QByteArray name = dir.ReadBytes(nameSize);
                if(name.isEmpty() || name.contains('/') || name.contains('\0'))
                {
                    ThrowDamaged();
                }
                if(name != "." && name != "..")
                {
                    Visit(number, prefix % NNameDecoder::Decode(name), depth + 1); // % allocates no spare memory
                }
            }
            dir.Seek(start + length);
        }
    }

    void Visit(quint32 number, const QString& path, int depth)
    {
        this->pathText += path.size();
        if(depth > 128 || path.size() > 4096 || this->entries.size() >= MAX_ENTRIES || this->pathText > MAX_PATH_TEXT)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const QByteArray head = ReadInode(number);
        NByteParser inode(head);
        const NUnixMode mode(inode.ReadLe16());
        if(!depth && !mode.IsDirectory())
        {
            ThrowDamaged();
        }
        if(!mode.IsDirectory() && !mode.IsFile() && !mode.IsSymLink())
        {
            return; // never recreate devices or sockets
        }

        NArchiveEntry entry;
        entry.path = path;
        inode.Seek(16);
        entry.modified = NTimeDecoder::FromUnix(inode.ReadLe32());
        entry.isExecutable = mode.IsExecutable();
        entry.isDirectory = mode.IsDirectory();
        if(entry.isDirectory)
        {
            if(this->directories.contains(number))
            {
                ThrowDamaged(); // a loop
            }
            this->directories.insert(number);
            if(depth)
            {
                this->entries.push_back(entry);
            }
            ReadDirectory(this->volume.ReadLayout(head), depth ? path + QLatin1Char('/') : QString(), depth);
            return;
        }

        const quint64 size = NExtVolume::ReadSize(head);
        entry.size = static_cast<qint64>(size);
        inode.Seek(26);
        const bool hasLinks = mode.IsFile() && inode.ReadLe16() > 1;
        if(hasLinks)
        {
            const auto found = this->linkedFiles.constFind(number);
            if(found != this->linkedFiles.cend())
            {
                entry.isHardLink = true;
                entry.linkTarget = this->entries.at(found.value()).path;
                this->entries.push_back(std::move(entry));
                return;
            }
            this->linkedFiles.insert(number, this->entries.size());
        }
        inode.Seek(32);
        const quint32 flags = inode.ReadLe32();
        if(mode.IsSymLink() && size <= 60 && !(flags & EXTENTS))
        {
            inode.Seek(40);
            entry.linkTarget = NNameDecoder::Decode(inode.ReadBytes(size));
            entry.size = 0;
            this->entries.push_back(std::move(entry));
            return;
        }
        entry.isLinkData = mode.IsSymLink();
        this->files.push_back({ this->entries.size(), number });
        this->entries.push_back(std::move(entry));
    }

    NExtVolume volume;
    std::vector<NFile> files; // with data. Each one is a group.
    // Only used while listing
    QSet<quint32> directories;
    QHash<quint32, qsizetype> linkedFiles; // inode → its first entry
    QHash<quint64, QByteArray> inodeCache;
    quint64 directoryBlocks = 0;
    qint64 pathText = 0;
};

}

QStringList NExtFormat::GetSuffixes() const
{
    return { QStringLiteral("ext"), QStringLiteral("ext2"), QStringLiteral("ext3"), QStringLiteral("ext4"), QStringLiteral("img"), QStringLiteral("raw") };
}

bool NExtFormat::IsMatch(const NFileReader& file) const
{
    if(file.GetSize() < SUPER + 1024 || file.Peek(SUPER + 56, 2) != QByteArrayLiteral("\x53\xef"))
    {
        return false;
    }
    const QByteArray head = file.ReadBlock(SUPER, 80);
    const quint32 shift = qFromLittleEndian<quint32>(head.constData() + 24);
    const bool match = shift <= 6 && qFromLittleEndian<quint32>(head.constData() + 76) <= 1 &&
                       qFromLittleEndian<quint32>(head.constData() + 20) == (shift == 0 ? 1U : 0U);
    return match;
}

NArchiveReaderPtr NExtFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = std::make_unique<NExtReader>(file);
    return reader;
}

}
