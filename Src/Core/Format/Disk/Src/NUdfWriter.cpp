#include "NUdfWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 2048;
constexpr quint32 LIST_START = 32; // of the volume descriptors, in sectors
constexpr quint32 LIST_COPY_START = 48;
constexpr quint32 LIST_LENGTH = 16;
constexpr quint32 INTEGRITY_START = 64;
constexpr quint32 ANCHOR_SECTOR = 256;
constexpr quint32 PARTITION_START = ANCHOR_SECTOR + 1;
constexpr quint32 FIRST_NODE = 2; // blocks of the partition, behind the file set and its end
constexpr quint16 REVISION = 0x0102;

enum class NTag : quint16
{
    PRIMARY_VOLUME = 1,
    ANCHOR = 2,
    VOLUME_INFO = 4,
    PARTITION = 5,
    LOGICAL_VOLUME = 6,
    FREE_SPACE = 7,
    END = 8,
    INTEGRITY = 9,
    FILE_SET = 256,
    NAME = 257,
    FILE = 261
};

[[nodiscard]] quint16 GetCrc(std::span<const quint8> data)
{
    constexpr quint16 POLYNOMIAL = 0x1021;
    quint16 crc = 0;
    for(const quint8 value : data)
    {
        crc = static_cast<quint16>(crc ^ value << 8);
        for(int bit = 0; bit < 8; bit++)
        {
            crc = static_cast<quint16>((crc & 0x8000) != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1);
        }
    }
    return crc;
}

// Puts the tag before the content of a descriptor. sector: where it will be
[[nodiscard]] std::vector<quint8> AddTag(NTag tag, quint32 sector, const NByteBuilder& content)
{
    constexpr quint16 VERSION = 2;
    constexpr size_t CHECKSUM_POS = 4;
    NByteBuilder out;
    out.AddLe(static_cast<quint16>(tag));
    out.AddLe(VERSION);
    out.AddLe(quint32{ 0 }); // the checksum, and the number of the volume
    out.AddLe(GetCrc(content.GetBytes()));
    out.AddLe(static_cast<quint16>(content.GetBytes().size()));
    out.AddLe(sector);
    const quint8 sum = std::accumulate(out.GetBytes().begin(), out.GetBytes().end(), quint8{ 0 }, [](quint8 total, quint8 value)
                                       {
                                           return static_cast<quint8>(total + value);
                                       });
    out.SetBytes(CHECKSUM_POS, std::array{ sum });
    out.AddBytes(content.GetBytes());
    return out.GetBytes();
}

// The fields that many descriptors have in common
class NFieldBuilder final
{
public:
    [[nodiscard]] static QByteArray EncodeName(const QString& name)
    {
        constexpr char16_t LAST_NARROW = 0xFF;
        const bool isNarrow = std::ranges::all_of(name, [](QChar letter)
                                                  {
                                                      return letter.unicode() <= LAST_NARROW;
                                                  });
        QByteArray encoded(1, isNarrow ? char{ 8 } : char{ 16 });
        for(const QChar letter : name)
        {
            if(!isNarrow)
            {
                encoded += static_cast<char>(letter.unicode() >> 8);
            }
            encoded += static_cast<char>(letter.unicode() & 0xFF);
        }
        return encoded;
    }

    // A text in a field of a fixed size, with its length in the last byte
    static void AddText(NByteBuilder& out, const QString& text, qsizetype size)
    {
        QByteArray encoded;
        for(qsizetype length = text.size(); encoded.isEmpty() && length > 0; length--)
        {
            const QByteArray candidate = EncodeName(text.first(length));
            encoded = candidate.size() < size ? candidate : QByteArray();
        }
        out.AddBytes(NPackField::Pad(encoded, size - 1));
        out.AddU8(static_cast<quint8>(encoded.size()));
    }

    static void AddLetters(NByteBuilder& out)
    {
        constexpr qsizetype SIZE = 64;
        out.AddBytes(NPackField::Pad(QByteArrayLiteral("\0OSTA Compressed Unicode"), SIZE));
    }

    // Who made something, or which rules it follows
    static void AddOwner(NByteBuilder& out, const QByteArray& name, bool hasRevision)
    {
        constexpr qsizetype NAME_SIZE = 23;
        constexpr qsizetype SUFFIX_SIZE = 8;
        out.AddU8(0);
        out.AddBytes(NPackField::Pad(name, NAME_SIZE));
        NByteBuilder suffix;
        suffix.AddLe(hasRevision ? REVISION : quint16{ 0 });
        suffix.Pad(SUFFIX_SIZE);
        out.AddBytes(suffix.GetBytes());
    }

    static void AddProgram(NByteBuilder& out)
    {
        AddOwner(out, QByteArrayLiteral("*NoAdZip"), false);
    }

    static void AddTime(NByteBuilder& out, const QDateTime& time)
    {
        constexpr quint16 IS_LOCAL = 0x1000;
        const QDateTime utc = (time.isValid() ? time : QDateTime::fromSecsSinceEpoch(0)).toUTC();
        out.AddLe(IS_LOCAL); // with a time zone of 0 minutes
        out.AddLe(static_cast<quint16>(utc.date().year()));
        for(const int part : { utc.date().month(), utc.date().day(), utc.time().hour(), utc.time().minute(), utc.time().second(), utc.time().msec() / 10, 0, 0 })
        {
            out.AddU8(static_cast<quint8>(part));
        }
    }

    // A place in the partition
    static void AddPlace(NByteBuilder& out, quint32 size, quint32 block, quint32 uniqueId)
    {
        out.AddLe(size);
        out.AddLe(block);
        out.AddLe(quint16{ 0 }); // the partition
        out.AddLe(quint16{ 0 });
        out.AddLe(uniqueId);
    }
};

class NUdfBuilder final
{
public:
    NUdfBuilder(const QList<NPackItem>& items, const QString& name)
        : tree(items)
        , name(name)
        , blocks(this->tree.GetNodes().size())
    {
        for(const auto& node : this->tree.GetNodes())
        {
            this->newest = node->item ? std::max(this->newest, node->item->modified) : this->newest;
        }
    }

    [[nodiscard]] NPackLayout Make()
    {
        const NPackLayout partition = MakePartition();
        const quint32 partitionSize = NPackField::Fit<quint32>(partition.GetSize() / SECTOR_SIZE);
        NPackLayout disc;
        disc.AddZeros(16 * SECTOR_SIZE);
        for(const char* const mark : { "BEA01", "NSR02", "TEA01" })
        {
            disc.AddData(QByteArray(1, '\0') + mark + '\x01');
            disc.Align(SECTOR_SIZE);
        }
        for(const quint32 start : { LIST_START, LIST_COPY_START })
        {
            disc.AddZeros(start * SECTOR_SIZE - disc.GetSize());
            disc.AddLayout(MakeVolumeList(start, partitionSize));
        }
        disc.AddZeros(INTEGRITY_START * SECTOR_SIZE - disc.GetSize());
        AddDescriptor(disc, NTag::INTEGRITY, INTEGRITY_START, MakeIntegrity(partitionSize));
        AddDescriptor(disc, NTag::END, INTEGRITY_START + 1, {});
        disc.AddZeros(ANCHOR_SECTOR * SECTOR_SIZE - disc.GetSize());
        AddDescriptor(disc, NTag::ANCHOR, ANCHOR_SECTOR, MakeAnchor());
        disc.AddLayout(partition);
        AddDescriptor(disc, NTag::ANCHOR, NPackField::Fit<quint32>(disc.GetSize() / SECTOR_SIZE), MakeAnchor());
        return disc;
    }

private:
    static constexpr size_t DESCRIPTOR_SIZE = 512 - 16; // without the tag
    static constexpr quint64 MAX_PIECE = 0x3FFFF800;    // whole sectors, just below 1 GB

    static void AddDescriptor(NPackLayout& out, NTag tag, quint32 sector, NByteBuilder content)
    {
        content.Pad(DESCRIPTOR_SIZE);
        if(content.GetBytes().empty())
        {
            content.AddBytes(QByteArray(static_cast<qsizetype>(DESCRIPTOR_SIZE), '\0'));
        }
        out.AddData(AddTag(tag, sector, content));
        out.Align(SECTOR_SIZE);
    }

    [[nodiscard]] static NByteBuilder MakeAnchor()
    {
        NByteBuilder out;
        for(const quint32 start : { LIST_START, LIST_COPY_START })
        {
            out.AddLe(static_cast<quint32>(LIST_LENGTH * SECTOR_SIZE));
            out.AddLe(start);
        }
        return out;
    }

    [[nodiscard]] NPackLayout MakeVolumeList(quint32 start, quint32 partitionSize) const
    {
        NPackLayout list;
        quint32 number = 0;
        const auto add = [&](NTag tag, const std::function<void(NByteBuilder&)>& fill)
        {
            NByteBuilder content;
            content.AddLe(number + 1);
            fill(content);
            AddDescriptor(list, tag, start + number, content);
            number++;
        };
        add(NTag::PRIMARY_VOLUME, [this](NByteBuilder& out)
            {
                MakePrimaryVolume(out);
            });
        add(NTag::VOLUME_INFO, [this](NByteBuilder& out)
            {
                constexpr qsizetype NAME_SIZE = 128;
                constexpr qsizetype INFO_SIZE = 3 * 36;
                NFieldBuilder::AddOwner(out, QByteArrayLiteral("*UDF LV Info"), true);
                NFieldBuilder::AddLetters(out);
                NFieldBuilder::AddText(out, this->name, NAME_SIZE);
                out.AddBytes(QByteArray(INFO_SIZE, '\0'));
                NFieldBuilder::AddProgram(out);
            });
        add(NTag::PARTITION, [partitionSize](NByteBuilder& out)
            {
                constexpr quint16 IS_USED = 1;
                constexpr quint32 READ_ONLY = 1;
                constexpr qsizetype USE_SIZE = 128;
                out.AddLe(IS_USED);
                out.AddLe(quint16{ 0 }); // its number
                NFieldBuilder::AddOwner(out, QByteArrayLiteral("+NSR02"), false);
                out.AddBytes(QByteArray(USE_SIZE, '\0'));
                out.AddLe(READ_ONLY);
                out.AddLe(PARTITION_START);
                out.AddLe(partitionSize);
                NFieldBuilder::AddProgram(out);
            });
        add(NTag::LOGICAL_VOLUME, [this](NByteBuilder& out)
            {
                MakeLogicalVolume(out);
            });
        add(NTag::FREE_SPACE, [](NByteBuilder& out)
            {
                out.AddLe(quint32{ 0 });
            });
        AddDescriptor(list, NTag::END, start + number, {});
        return list;
    }

    void MakePrimaryVolume(NByteBuilder& out) const
    {
        constexpr qsizetype NAME_SIZE = 32;
        constexpr qsizetype SET_NAME_SIZE = 128;
        constexpr quint16 INTERCHANGE_LEVEL = 2;
        constexpr int ID_DIGITS = 16;
        constexpr qsizetype EXTENTS_SIZE = 16;
        out.AddLe(quint32{ 0 }); // its number
        NFieldBuilder::AddText(out, this->name, NAME_SIZE);
        for(const quint16 value : { quint16{ 1 }, quint16{ 1 }, INTERCHANGE_LEVEL, INTERCHANGE_LEVEL })
        {
            out.AddLe(value);
        }
        out.AddLe(quint32{ 1 }); // the sets of letters
        out.AddLe(quint32{ 1 });
        // The set has to start with a number that is hardly there twice.
        const quint64 number = static_cast<quint64>(this->newest.isValid() ? this->newest.toMSecsSinceEpoch() : 0);
        NFieldBuilder::AddText(out, QStringLiteral("%1 %2").arg(number, ID_DIGITS, 16, QLatin1Char('0')).arg(this->name), SET_NAME_SIZE);
        NFieldBuilder::AddLetters(out);
        NFieldBuilder::AddLetters(out);
        out.AddBytes(QByteArray(EXTENTS_SIZE, '\0'));
        NFieldBuilder::AddProgram(out);
        NFieldBuilder::AddTime(out, this->newest);
        NFieldBuilder::AddProgram(out);
    }

    void MakeLogicalVolume(NByteBuilder& out) const
    {
        constexpr qsizetype NAME_SIZE = 128;
        constexpr qsizetype USE_SIZE = 128;
        constexpr quint8 MAP_SIZE = 6;
        NFieldBuilder::AddLetters(out);
        NFieldBuilder::AddText(out, this->name, NAME_SIZE);
        out.AddLe(static_cast<quint32>(SECTOR_SIZE));
        NFieldBuilder::AddOwner(out, QByteArrayLiteral("*OSTA UDF Compliant"), true);
        NFieldBuilder::AddPlace(out, SECTOR_SIZE, 0, 0); // the file set
        out.AddLe(quint32{ MAP_SIZE });
        out.AddLe(quint32{ 1 });
        NFieldBuilder::AddProgram(out);
        out.AddBytes(QByteArray(USE_SIZE, '\0'));
        out.AddLe(static_cast<quint32>(2 * SECTOR_SIZE));
        out.AddLe(INTEGRITY_START);
        out.AddU8(1); // one partition
        out.AddU8(MAP_SIZE);
        out.AddLe(quint16{ 1 });
        out.AddLe(quint16{ 0 });
    }

    [[nodiscard]] NByteBuilder MakeIntegrity(quint32 partitionSize) const
    {
        constexpr quint32 IS_CLOSED = 1;
        constexpr quint32 USE_SIZE = 46;
        constexpr quint32 RESERVED_IDS = 16;
        constexpr size_t ID_PART_SIZE = 32;
        const auto& nodes = this->tree.GetNodes();
        const quint32 folderCount = static_cast<quint32>(std::ranges::count_if(nodes, [](const auto& node)
                                                                               {
                                                                                   return node->IsDirectory();
                                                                               }));
        NByteBuilder nextId;
        nextId.AddLe(static_cast<quint64>(RESERVED_IDS + nodes.size()));
        nextId.Pad(ID_PART_SIZE);
        NByteBuilder out;
        NFieldBuilder::AddTime(out, this->newest);
        out.AddLe(IS_CLOSED);
        out.AddLe(quint64{ 0 });
        out.AddBytes(nextId.GetBytes());
        out.AddLe(quint32{ 1 });
        out.AddLe(USE_SIZE);
        out.AddLe(quint32{ 0 }); // free blocks
        out.AddLe(partitionSize);
        NFieldBuilder::AddProgram(out);
        out.AddLe(static_cast<quint32>(nodes.size()) - folderCount);
        out.AddLe(folderCount);
        for(int count = 0; count < 3; count++)
        {
            out.AddLe(REVISION); // that is needed to read, to write, and the newest one that wrote
        }
        return out;
    }

    [[nodiscard]] NByteBuilder MakeFileSet() const
    {
        constexpr quint16 INTERCHANGE_LEVEL = 3;
        constexpr qsizetype LONG_NAME_SIZE = 128;
        constexpr qsizetype NAME_SIZE = 32;
        NByteBuilder out;
        NFieldBuilder::AddTime(out, this->newest);
        out.AddLe(INTERCHANGE_LEVEL);
        out.AddLe(INTERCHANGE_LEVEL);
        out.AddLe(quint32{ 1 }); // the sets of letters
        out.AddLe(quint32{ 1 });
        out.AddLe(quint64{ 0 }); // its number
        NFieldBuilder::AddLetters(out);
        NFieldBuilder::AddText(out, this->name, LONG_NAME_SIZE);
        NFieldBuilder::AddLetters(out);
        NFieldBuilder::AddText(out, this->name, NAME_SIZE);
        NFieldBuilder::AddText(out, {}, NAME_SIZE);
        NFieldBuilder::AddText(out, {}, NAME_SIZE);
        NFieldBuilder::AddPlace(out, SECTOR_SIZE, GetBlock(this->tree.GetRoot()), 0);
        NFieldBuilder::AddOwner(out, QByteArrayLiteral("*OSTA UDF Compliant"), true);
        return out;
    }

    [[nodiscard]] static quint32 GetBlock(const NPackNode& node)
    {
        const quint32 block = NPackField::Fit<quint32>(FIRST_NODE + node.index);
        return block;
    }

    [[nodiscard]] static quint32 GetId(const NPackNode& node)
    {
        constexpr quint32 RESERVED_IDS = 16;
        const quint32 id = node.parent ? static_cast<quint32>(RESERVED_IDS + node.index) : 0;
        return id;
    }

    // The names in a folder. start: the block where they will be
    [[nodiscard]] static std::vector<quint8> MakeNames(const NPackNode& folder, quint64 start)
    {
        constexpr quint8 IS_FOLDER = 2;
        constexpr quint8 IS_PARENT = 8;
        constexpr qsizetype MAX_NAME_SIZE = 255;
        constexpr size_t TAG_SIZE = 16;
        NByteBuilder out;
        const auto add = [&](const NPackNode& node, quint8 flags, const QByteArray& name)
        {
            NByteBuilder entry;
            entry.AddLe(quint16{ 1 }); // version
            entry.AddU8(flags);
            entry.AddU8(static_cast<quint8>(name.size()));
            NFieldBuilder::AddPlace(entry, SECTOR_SIZE, GetBlock(node), GetId(node));
            entry.AddLe(quint16{ 0 });
            entry.AddBytes(name);
            static_assert(TAG_SIZE % sizeof(quint32) == 0);
            entry.Pad(sizeof(quint32));
            out.AddBytes(AddTag(NTag::NAME, static_cast<quint32>(start + out.GetBytes().size() / SECTOR_SIZE), entry));
        };
        add(folder.parent ? *folder.parent : folder, IS_FOLDER | IS_PARENT, {});
        for(const NPackNode* const child : folder.children)
        {
            const QByteArray name = NFieldBuilder::EncodeName(child->name);
            if(name.size() > MAX_NAME_SIZE)
            {
                ThrowUnsupported(child->item->path);
            }
            add(*child, child->IsDirectory() ? IS_FOLDER : 0, name);
        }
        return out.GetBytes();
    }

    // Where a link leads, part by part
    [[nodiscard]] static std::vector<quint8> MakeTarget(const QString& target)
    {
        constexpr quint8 ROOT = 2;
        constexpr quint8 PARENT = 3;
        constexpr quint8 CURRENT = 4;
        constexpr quint8 NAME = 5;
        NByteBuilder out;
        const auto add = [&out](quint8 kind, const QByteArray& name)
        {
            out.AddU8(kind);
            out.AddU8(NPackField::Fit<quint8>(static_cast<quint64>(name.size())));
            out.AddLe(quint16{ 0 });
            out.AddBytes(name);
        };
        if(target.startsWith(QLatin1Char('/')))
        {
            add(ROOT, {});
        }
        for(const QString& part : target.split(QLatin1Char('/'), Qt::SkipEmptyParts))
        {
            if(part == QLatin1StringView("."))
            {
                add(CURRENT, {});
            }
            else if(part == QLatin1StringView(".."))
            {
                add(PARENT, {});
            }
            else
            {
                add(NAME, NFieldBuilder::EncodeName(part));
            }
        }
        return out.GetBytes();
    }

    // The description of a file or folder, which fills one block
    [[nodiscard]] std::vector<quint8> MakeNode(const NPackNode& node, quint64 size, quint64 start) const
    {
        constexpr quint16 STRATEGY = 4;
        constexpr quint8 KIND_FOLDER = 4;
        constexpr quint8 KIND_FILE = 5;
        constexpr quint8 KIND_LINK = 12;
        constexpr quint16 HAS_SHORT_PLACES = 0;
        constexpr quint32 NO_OWNER = 0xFFFFFFFF;
        constexpr quint32 CAN_READ = 0x1084;
        constexpr quint32 CAN_RUN = 0x0421;
        constexpr quint32 WRITER_CAN_CHANGE = 0x6000; // the owner can delete it, and change its attributes
        const bool isLink = node.item && node.item->IsLink();
        const QDateTime modified = node.item ? node.item->modified : this->newest;
        const auto folderCount = std::ranges::count_if(node.children, &NPackNode::IsDirectory);
        NByteBuilder out;
        out.AddLe(quint32{ 0 });
        out.AddLe(STRATEGY);
        out.AddLe(quint16{ 0 });
        out.AddLe(quint16{ 1 });
        out.AddU8(0);
        out.AddU8(node.IsDirectory() ? KIND_FOLDER : isLink ? KIND_LINK
                                                            : KIND_FILE);
        out.AddLe(quint32{ 0 }); // the node above
        out.AddLe(quint16{ 0 });
        out.AddLe(HAS_SHORT_PLACES);
        out.AddLe(NO_OWNER);
        out.AddLe(NO_OWNER);
        out.AddLe(CAN_READ | WRITER_CAN_CHANGE | (node.IsDirectory() || node.item->isExecutable ? CAN_RUN : 0));
        out.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(node.IsDirectory() ? folderCount + 1 : 1)));
        out.AddLe(quint16{ 0 }); // records
        out.AddLe(quint32{ 0 });
        out.AddLe(size);
        out.AddLe((size + SECTOR_SIZE - 1) / SECTOR_SIZE);
        for(int count = 0; count < 3; count++)
        {
            NFieldBuilder::AddTime(out, modified);
        }
        out.AddLe(quint32{ 1 }); // checkpoint
        out.AddBytes(QByteArray(16, '\0'));
        NFieldBuilder::AddProgram(out);
        out.AddLe(quint64{ GetId(node) });
        out.AddLe(quint32{ 0 });
        NByteBuilder places;
        for(quint64 position = 0; position < size; position += MAX_PIECE)
        {
            places.AddLe(static_cast<quint32>(std::min(MAX_PIECE, size - position)));
            places.AddLe(NPackField::Fit<quint32>(start + position / SECTOR_SIZE));
        }
        out.AddLe(static_cast<quint32>(places.GetBytes().size()));
        out.AddBytes(places.GetBytes());
        std::vector<quint8> block = AddTag(NTag::FILE, GetBlock(node), out);
        if(block.size() > SECTOR_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        block.resize(SECTOR_SIZE);
        return block;
    }

    // First all nodes, then what is in the folders, then the files
    [[nodiscard]] NPackLayout MakePartition()
    {
        const auto& allNodes = this->tree.GetNodes();
        const quint64 dataStart = FIRST_NODE + allNodes.size();
        NPackLayout data;
        for(const bool isFolder : { true, false })
        {
            for(const auto& node : allNodes)
            {
                if(node->IsDirectory() != isFolder)
                {
                    continue;
                }
                const quint64 start = dataStart + data.GetSize() / SECTOR_SIZE;
                const quint64 before = data.GetSize();
                if(isFolder)
                {
                    data.AddData(MakeNames(*node, start));
                }
                else if(node->item->IsLink())
                {
                    data.AddData(MakeTarget(node->item->linkTarget));
                }
                else
                {
                    data.AddFile(*node->item);
                }
                this->blocks[node->index] = MakeNode(*node, data.GetSize() - before, start);
                data.Align(SECTOR_SIZE);
            }
        }
        NPackLayout partition;
        AddDescriptor(partition, NTag::FILE_SET, 0, MakeFileSet());
        AddDescriptor(partition, NTag::END, 1, {});
        for(const std::vector<quint8>& block : this->blocks)
        {
            partition.AddData(block);
        }
        partition.AddLayout(data);
        return partition;
    }

    NPackTree tree;
    QString name;
    QDateTime newest;
    std::vector<std::vector<quint8>> blocks; // the nodes
};

}

QStringList NUdfWriter::GetSuffixes() const
{
    return { QStringLiteral("udf") };
}

bool NUdfWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NUdfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = QFileInfo(out.GetPath()).completeBaseName();
    NUdfBuilder(job.items, name).Make().Write(input, out);
}

}
