#include "NExtFormat.h"

#include <QHash>
#include <QSet>
#include <QtEndian>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER = 1024;
constexpr quint32 ROOT = 2;
constexpr quint32 EXTENTS = 0x80000;
constexpr quint32 FILE_TYPE = 0x2;
constexpr quint32 LONG_BLOCKS = 0x80;
constexpr quint32 SUPPORTED = FILE_TYPE | 0x40 | LONG_BLOCKS | 0x200 | 0x2000; // extents, flex_bg, checksum seed
constexpr quint32 MAX_ENTRIES = 500000;
constexpr quint32 MAX_NODES = 2000000;

struct NLayout
{
    std::vector<NExtent> extents;
    std::vector<NSparsePiece> pieces;
    quint64 stored = 0;
    quint64 size = 0;
};

class NExtReader final
{
public:
    explicit NExtReader(NFileReaderPtr file)
        : file(std::move(file))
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
            // This also excludes images that need journal replay.
            ThrowUnsupported(QStringLiteral("EXT features"));
        }
        this->unit = 1024ULL << shift;
        this->descriptors = (first + 1) * this->unit;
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
    }

    NArchiveReaderPtr Open()
    {
        Visit(ROOT, {}, 0);
        return std::move(this->reader);
    }

private:
    [[nodiscard]] quint64 Offset(quint64 block) const
    {
        if(!block || block >= this->blocks)
        {
            ThrowDamaged();
        }
        return block * this->unit;
    }

    QByteArray Inode(quint32 number) const
    {
        if(!number || number > this->inodes)
        {
            ThrowDamaged();
        }
        const quint64 group = (number - 1) / this->perGroup;
        const quint64 index = (number - 1) % this->perGroup;
        NByteParser descriptor(this->file->ReadBlock(this->descriptors + group * this->descriptorSize, this->descriptorSize));
        descriptor.Seek(8);
        quint64 table = descriptor.ReadLe32();
        if(this->features & LONG_BLOCKS)
        {
            descriptor.Seek(40);
            table |= quint64{ descriptor.ReadLe32() } << 32;
        }
        const QByteArray inode = this->file->ReadBlock(Offset(table) + index * this->inodeSize, 128);
        return inode;
    }

    void Add(NLayout& layout, quint64 logical, quint64 physical, quint64 count)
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
        if(++this->nodes > MAX_NODES)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        layout.pieces.push_back({ pos, bytes });
        layout.extents.push_back({ offset, bytes });
        layout.stored += bytes;
    }

    // Classic direct, single, double and triple indirect pointers. A zero skips the whole subtree.
    void Classic(NLayout& layout, quint64 logical, quint64 block, int depth)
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
        const quint64 stride = depth == 1 ? 1 : depth == 2 ? count : count * count;
        NByteParser table(ReadNode(block));
        for(quint64 i = 0; i < count && logical * this->unit < layout.size; ++i)
        {
            Classic(layout, logical, table.ReadLe32(), depth - 1);
            logical += stride;
        }
    }

    QByteArray ReadNode(quint64 block)
    {
        if(++this->nodes > MAX_NODES || this->metadata.contains(block))
        {
            ThrowDamaged();
        }
        this->metadata.insert(block);
        const QByteArray bytes = this->file->ReadBlock(Offset(block), this->unit);
        return bytes;
    }

    void Extents(NLayout& layout, const QByteArray& bytes, int expectedDepth)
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
                Extents(layout, ReadNode(child), depth - 1);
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

    void Directory(const NLayout& layout, const QString& prefix, int depth)
    {
        if(layout.size != layout.stored || layout.size % this->unit)
        {
            ThrowDamaged();
        }
        for(const NExtent& extent : layout.extents)
        {
            for(quint64 pos = 0; pos < extent.size; pos += this->unit)
            {
                const QByteArray block = ReadNode((extent.offset + pos) / this->unit);
                NByteParser dir(block);
                while(dir.GetLeft())
                {
                    const quint64 start = dir.GetPos();
                    const quint32 number = dir.ReadLe32();
                    const quint16 length = dir.ReadLe16();
                    const quint16 names = dir.ReadLe16();
                    const quint16 nameSize = (this->features & FILE_TYPE) ? names & 255 : names;
                    if(length < 8 || length % 4 || length > this->unit - start || nameSize > length - 8)
                    {
                        ThrowDamaged();
                    }
                    if(number)
                    {
                        const QByteArray name = dir.ReadBytes(nameSize);
                        if(name.isEmpty() || name.contains('/') || name.contains('\0') || name.contains('\\'))
                        {
                            ThrowDamaged();
                        }
                        if(name != "." && name != "..")
                        {
                            Visit(number, prefix + NNameDecoder::Decode(name), depth + 1);
                        }
                    }
                    dir.Seek(start + length);
                }
            }
        }
    }

    void Visit(quint32 number, const QString& path, int depth)
    {
        if(depth > 128 || path.size() > 4096 || ++this->entries > MAX_ENTRIES)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        NByteParser inode(Inode(number));
        const NUnixMode mode(inode.ReadLe16());
        if(!depth && !mode.IsDirectory())
        {
            ThrowDamaged();
        }
        if(!mode.IsDirectory() && !mode.IsFile() && !mode.IsSymLink())
        {
            return; // never recreate devices or sockets
        }
        if(mode.IsFile())
        {
            const auto found = this->regularFiles.constFind(number);
            const qsizetype index = this->reader->GetEntries().size();
            if(found != this->regularFiles.cend())
            {
                NArchiveEntry link;
                link.path = path;
                this->reader->AddEntry(std::move(link));
                this->reader->MakeHardLink(index, found.value());
                return;
            }
            this->regularFiles.insert(number, index);
        }
        inode.Seek(4);
        NLayout layout;
        layout.size = inode.ReadLe32();
        inode.Seek(16);
        NArchiveEntry entry;
        entry.path = path;
        entry.modified = NTimeDecoder::FromUnix(inode.ReadLe32());
        entry.isExecutable = mode.IsExecutable();
        entry.isDirectory = mode.IsDirectory();
        inode.Seek(32);
        const quint32 flags = inode.ReadLe32();
        if(flags & (0x800U | 0x10000000U | 0x4U))
        {
            ThrowUnsupported(QStringLiteral("EXT encrypted/inline/compressed inode"));
        }
        inode.Seek(40);
        const QByteArray data = inode.ReadBytes(60);
        if(mode.IsFile())
        {
            inode.Seek(108);
            layout.size |= quint64{ inode.ReadLe32() } << 32;
        }
        if(layout.size > (2ULL << 40))
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        if(mode.IsSymLink() && layout.size <= 60 && !(flags & EXTENTS))
        {
            entry.linkTarget = NNameDecoder::Decode(data.first(static_cast<qsizetype>(layout.size)));
            this->reader->AddEntry(std::move(entry));
            return;
        }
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
        if(entry.isDirectory)
        {
            if(depth)
            {
                this->reader->AddEntry(entry);
            }
            Directory(layout, depth ? path + QLatin1Char('/') : QString(), depth);
            return;
        }
        entry.size = static_cast<qint64>(layout.size);
        entry.isLinkData = mode.IsSymLink();
        if(layout.stored == layout.size)
        {
            layout.pieces.clear();
        }
        else if(!layout.stored)
        {
            layout.pieces.push_back({ 0, 0 });
        }
        this->reader->AddStream([file = this->file, extents = std::move(layout.extents)]
                                {
                                    auto source = std::make_unique<NFileSource>(file, extents);
                                    return source;
                                });
        this->reader->AddFile(std::move(entry), NPackedFile{ 0, layout.stored, std::nullopt, std::move(layout.pieces), {} });
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    QSet<quint64> metadata;
    QHash<quint32, qsizetype> regularFiles;
    quint64 unit = 0;
    quint64 blocks = 0;
    quint64 descriptors = 0;
    quint32 inodes = 0;
    quint32 features = 0;
    quint32 perGroup = 0;
    quint16 inodeSize = 0;
    quint16 descriptorSize = 32;
    quint32 entries = 0;
    quint32 nodes = 0;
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
    NArchiveReaderPtr reader = NExtReader(file).Open();
    return reader;
}

}
