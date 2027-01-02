#include "NHfsFormat.h"

#include "NAppleFile.h"
#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NOldMacDisk.h"
#include "NRunSource.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"
#include "NVolumeTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_OFFSET = 1024;
constexpr quint64 HEADER_SIZE = 512;
constexpr quint32 ROOT_PARENT = 1;
constexpr quint32 ROOT = 2;
constexpr quint32 EXTENTS_FILE = 3;
constexpr quint32 CATALOG_FILE = 4;
constexpr quint32 ATTRIBUTES_FILE = 8;
constexpr quint8 DATA_FORK = 0;
constexpr quint8 RESOURCE_FORK = 0xFF;

struct NFork
{
    quint64 size = 0;
    std::vector<NDataRun> runs;
};

// Where the volume starts. Old disks have an HFS volume around it.
std::optional<quint64> FindVolume(const NFileReader& file)
{
    const QByteArray header = file.Peek(HEADER_OFFSET, HEADER_SIZE);
    std::optional<quint64> start;
    if(header.size() < static_cast<qsizetype>(HEADER_SIZE))
    {
        return start;
    }
    if(header.startsWith("H+") || header.startsWith("HX"))
    {
        start = 0;
    }
    else if(header.startsWith("BD") && header.mid(0x7C, 2) == "H+")
    {
        constexpr quint64 SECTOR = 512;
        NByteParser parser(header);
        parser.Seek(0x14);
        const quint64 blockSize = parser.ReadBe32();
        parser.Seek(0x1C);
        const quint64 firstBlock = parser.ReadBe16() * SECTOR;
        parser.Seek(0x7E);
        start = firstBlock + parser.ReadBe16() * blockSize;
    }
    return start;
}

class NHfsParser final
{
public:
    NHfsParser(NFileReaderPtr container, quint64 start)
        : file(start == 0 ? std::move(container) : std::make_shared<NFileReader>(container, std::vector<NExtent>{ { start, container->GetSize() - start } }))
    {
    }

    NArchiveReaderPtr Parse()
    {
        NByteParser header(this->file->ReadBlock(HEADER_OFFSET, HEADER_SIZE));
        header.Seek(40);
        this->blockSize = header.ReadBe32();
        if(!std::has_single_bit(this->blockSize) || this->blockSize < HEADER_SIZE)
        {
            ThrowDamaged();
        }
        header.Seek(192);
        const QByteArray extents = header.ReadBytes(FORK_SIZE);
        const QByteArray catalog = header.ReadBytes(FORK_SIZE);
        const QByteArray attributes = header.ReadBytes(FORK_SIZE);
        ReadTree(ReadFork(EXTENTS_FILE, DATA_FORK, extents), [this](NByteParser& key, NByteParser& record)
                 {
                     ReadMoreExtents(key, record);
                 });
        ReadTree(ReadFork(ATTRIBUTES_FILE, DATA_FORK, attributes), [this](NByteParser& key, NByteParser& record)
                 {
                     ReadAttribute(key, record);
                 });
        ReadTree(ReadFork(CATALOG_FILE, DATA_FORK, catalog), [this](NByteParser& key, NByteParser& record)
                 {
                     ReadCatalogRecord(key, record);
                 });
        for(const NHardLink& link : this->hardLinks)
        {
            const auto target = this->linkTargets.constFind(link.number);
            if(target != this->linkTargets.cend())
            {
                this->tree.AddName(link.parent, *target, link.name);
            }
        }
        auto reader = std::make_unique<NPackedReader>();
        this->tree.AddTo(*reader, ROOT);
        return reader;
    }

private:
    static constexpr quint64 FORK_SIZE = 80;
    static constexpr int EXTENTS_PER_RECORD = 8;
    using NVisit = std::function<void(NByteParser& key, NByteParser& record)>;

    struct NHardLink
    {
        quint32 parent;
        quint32 number;
        QString name;
    };

    // Adds the runs of 8 extents. Returns their number of blocks.
    quint32 ReadExtents(NByteParser& parser, std::vector<NDataRun>& runs) const
    {
        quint32 total = 0;
        for(int index = 0; index < EXTENTS_PER_RECORD; index++)
        {
            const quint64 start = parser.ReadBe32();
            const quint64 count = parser.ReadBe32();
            if(count > 0)
            {
                runs.push_back({ start * this->blockSize, count * this->blockSize });
                total += static_cast<quint32>(count);
            }
        }
        return total;
    }

    NFork ReadFork(quint32 fileId, quint8 kind, const QByteArray& data) const
    {
        NByteParser parser(data);
        NFork fork;
        fork.size = parser.ReadBe64();
        parser.Skip(sizeof(quint32));
        const quint32 blockCount = parser.ReadBe32();
        quint32 known = ReadExtents(parser, fork.runs);
        // Files in many pieces have more extents in a file of their own.
        const auto more = this->moreExtents.constFind(quint64{ fileId } << 8 | kind);
        while(known < blockCount && more != this->moreExtents.cend())
        {
            const auto next = more->find(known);
            if(next == more->end())
            {
                break;
            }
            NByteParser extents(next->second);
            const quint32 count = ReadExtents(extents, fork.runs);
            if(count == 0)
            {
                break;
            }
            known += count;
        }
        NRunSource::Cut(fork.runs, fork.size);
        return fork;
    }

    static NFileReaderPtr OpenFork(const NFileReaderPtr& file, const NFork& fork)
    {
        std::vector<NExtent> extents;
        for(const NDataRun& run : fork.runs)
        {
            extents.push_back({ *run.offset, run.size });
        }
        NFileReaderPtr view = std::make_shared<NFileReader>(file, extents);
        return view;
    }

    // Visits all records of a B-tree, from one leaf to the next.
    void ReadTree(const NFork& fork, const NVisit& visit) const
    {
        constexpr quint64 DESCRIPTOR_SIZE = 14;
        constexpr quint8 LEAF = 0xFF;
        if(fork.size == 0)
        {
            return;
        }
        const NFileReaderPtr view = OpenFork(this->file, fork);
        NByteParser header(view->ReadBlock(0, HEADER_SIZE));
        header.Seek(DESCRIPTOR_SIZE + 10);
        quint64 node = header.ReadBe32();
        header.Skip(sizeof(quint32));
        const quint64 nodeSize = header.ReadBe16();
        if(!std::has_single_bit(nodeSize) || nodeSize < HEADER_SIZE)
        {
            ThrowDamaged();
        }
        quint64 left = fork.size / nodeSize; // stops loops
        while(node != 0)
        {
            const QByteArray data = view->ReadBlock(node * nodeSize, nodeSize);
            NByteParser parser(data);
            node = parser.ReadBe32();
            parser.Skip(sizeof(quint32));
            const quint8 kind = parser.ReadU8();
            parser.Skip(1);
            const quint16 count = parser.ReadBe16();
            if(kind != LEAF || (count + quint64{ 1 }) * sizeof(quint16) > nodeSize || left-- == 0)
            {
                ThrowDamaged();
            }
            for(quint64 index = 0; index < count; index++)
            {
                NByteParser places(data);
                places.Seek(nodeSize - (index + 2) * sizeof(quint16));
                const quint16 end = places.ReadBe16();
                const quint16 start = places.ReadBe16();
                if(end < start || end > nodeSize)
                {
                    ThrowDamaged();
                }
                NByteParser record(data.mid(start, end - start));
                const quint16 keySize = record.ReadBe16();
                NByteParser key(record.ReadBytes(keySize));
                record.Skip(keySize & 1);
                visit(key, record);
            }
        }
    }

    void ReadMoreExtents(NByteParser& key, NByteParser& record)
    {
        const quint8 kind = key.ReadU8();
        key.Skip(1);
        const quint32 fileId = key.ReadBe32();
        const quint32 firstBlock = key.ReadBe32();
        this->moreExtents[quint64{ fileId } << 8 | kind][firstBlock] = record.ReadBytes(record.GetLeft());
    }

    static QString ReadName(NByteParser& parser)
    {
        const quint16 size = parser.ReadBe16();
        QString name;
        for(quint16 index = 0; index < size; index++)
        {
            name += QChar(parser.ReadBe16());
        }
        return name;
    }

    void ReadAttribute(NByteParser& key, NByteParser& record)
    {
        constexpr quint32 KIND_INLINE = 0x10;
        key.Skip(sizeof(quint16));
        const quint32 fileId = key.ReadBe32();
        key.Skip(sizeof(quint32));
        if(ReadName(key) == QLatin1StringView(NAppleFile::ATTRIBUTE_NAME) && record.ReadBe32() == KIND_INLINE)
        {
            record.Skip(sizeof(quint64));
            this->packedFiles.insert(fileId, record.ReadBytes(record.ReadBe32()));
        }
    }

    void ReadCatalogRecord(NByteParser& key, NByteParser& record)
    {
        constexpr quint16 KIND_FOLDER = 1;
        constexpr quint16 KIND_FILE = 2;
        const quint32 parent = key.ReadBe32();
        QString name = ReadName(key);
        const quint16 kind = record.ReadBe16();
        if(kind != KIND_FOLDER && kind != KIND_FILE)
        {
            return;
        }
        // The folder with the data of hard links has a name that no one can type.
        if(parent == ROOT && name == QString(4, QChar(0)) + QLatin1StringView("HFS+ Private Data"))
        {
            record.Skip(6);
            this->linkFolder = record.ReadBe32();
            return;
        }
        const bool isHidden = parent == ROOT && (name.startsWith(QLatin1StringView(".journal")) || name.startsWith(QLatin1StringView(".HFS+ Private")));
        if(parent == ROOT_PARENT || isHidden)
        {
            return;
        }
        // macOS stores letters and their accents one by one, and shows a slash where the file system has a colon.
        name = name.normalized(QString::NormalizationForm_C).replace(QLatin1Char('/'), QLatin1Char(':'));
        record.Skip(6);
        const quint32 id = record.ReadBe32();
        if(kind == KIND_FOLDER)
        {
            record.Skip(sizeof(quint32));
            NVolumeTree::NNode& node = this->tree.GetNode(id);
            node.entry.isDirectory = true;
            node.entry.modified = ReadTime(record.ReadBe32());
            this->tree.AddName(parent, id, name);
            return;
        }
        AddFile(parent, id, name, record);
    }

    void AddFile(quint32 parent, quint32 id, const QString& name, NByteParser& record)
    {
        constexpr quint32 TYPE_HARD_LINK = 0x686C6E6B;    // "hlnk"
        constexpr quint32 CREATOR_HARD_LINK = 0x6866732B; // "hfs+"
        record.Seek(record.GetPos() + sizeof(quint32));
        const quint32 modified = record.ReadBe32();
        record.Skip(5 * sizeof(quint32));
        record.Skip(1);
        const quint8 flags = record.ReadU8();
        const quint16 modeBits = record.ReadBe16();
        const quint32 linkNumber = record.ReadBe32();
        const quint32 type = record.ReadBe32();
        const quint32 creator = record.ReadBe32();
        record.Skip(32);
        const QByteArray data = record.ReadBytes(FORK_SIZE);
        const QByteArray resource = record.ReadBytes(FORK_SIZE);
        if(type == TYPE_HARD_LINK && creator == CREATOR_HARD_LINK)
        {
            this->hardLinks.push_back({ parent, linkNumber, name });
            return;
        }
        if(this->linkFolder != 0 && parent == this->linkFolder)
        {
            constexpr qsizetype PREFIX_SIZE = 5; // "iNode"
            this->linkTargets.insert(name.mid(PREFIX_SIZE).toUInt(), id);
        }
        else
        {
            this->tree.AddName(parent, id, name);
        }

        NVolumeTree::NNode& node = this->tree.GetNode(id);
        const NUnixMode mode(modeBits);
        node.entry.modified = ReadTime(modified);
        node.entry.isExecutable = mode.IsExecutable();
        node.entry.isLinkData = mode.IsSymLink();
        const auto packed = this->packedFiles.constFind(id);
        if((flags & NAppleFile::PACKED_FLAG) != 0 && packed != this->packedFiles.cend())
        {
            node.entry.size = static_cast<qint64>(NAppleFile::GetSize(*packed));
            node.open = [file = this->file, attribute = *packed, fork = ReadFork(id, RESOURCE_FORK, resource)]
            {
                NSourcePtr source = NAppleFile::Open(attribute, OpenFork(file, fork));
                return source;
            };
        }
        else
        {
            NFork fork = ReadFork(id, DATA_FORK, data);
            node.entry.size = static_cast<qint64>(fork.size);
            if(fork.size > 0)
            {
                node.open = [file = this->file, runs = std::move(fork.runs)]
                {
                    NSourcePtr source = std::make_unique<NRunSource>(file, runs);
                    return source;
                };
            }
        }
    }

    static QDateTime ReadTime(quint32 seconds)
    {
        constexpr qint64 SECONDS_1904_TO_1970 = 2082844800;
        QDateTime time;
        if(seconds != 0)
        {
            time = NTimeDecoder::FromUnix(seconds - SECONDS_1904_TO_1970);
        }
        return time;
    }

    NFileReaderPtr file;
    quint64 blockSize = 0;
    NVolumeTree tree;
    QHash<quint64, std::map<quint32, QByteArray>> moreExtents; // by file and fork, then by the first block
    QHash<quint32, QByteArray> packedFiles;                    // the attribute of each packed file
    quint32 linkFolder = 0;
    QHash<quint32, quint32> linkTargets; // files by the number that hard links use
    std::vector<NHardLink> hardLinks;
};

}

QStringList NHfsFormat::GetSuffixes() const
{
    return { QStringLiteral("hfs"), QStringLiteral("hfsx"), QStringLiteral("dsk"), QStringLiteral("mfs") };
}

bool NHfsFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindVolume(file).has_value() || NOldMacDisk::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NHfsFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<quint64> start = FindVolume(*file);
    if(!start && NOldMacDisk::IsMatch(*file))
    {
        NArchiveReaderPtr old = NOldMacDisk::Open(file);
        return old;
    }
    if(!start || *start >= file->GetSize())
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NHfsParser(file, *start).Parse();
    return reader;
}

}
