#include "NIsoWriter.h"

#include <QHash>
#include <QSet>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR = 2048;
constexpr quint32 FIRST_DESCRIPTOR = 16;
constexpr quint32 FIRST_FREE = FIRST_DESCRIPTOR + 3;         // after the two descriptors and the end mark
constexpr quint64 MAX_EXTENT = 0xFFFFFFFF / SECTOR * SECTOR; // larger files get several records
constexpr size_t MAX_RECORD = 255;
constexpr size_t MAX_FIELD = 250; // of the data in one Rock Ridge field
constexpr quint8 FLAG_DIRECTORY = 0x02;
constexpr quint8 FLAG_MORE_EXTENTS = 0x80;
constexpr quint32 MODE_FILE = 0100444;
constexpr quint32 MODE_EXECUTABLE = 0100555;
constexpr quint32 MODE_DIRECTORY = 0040555;
constexpr quint32 MODE_LINK = 0120777;

// The disc has two trees of directories: one with short names and Rock Ridge, and one for Joliet. Both lead to the same files.
constexpr size_t PLAIN = 0;
constexpr size_t JOLIET = 1;
constexpr size_t TREE_COUNT = 2;

struct NNode
{
    const NPackItem* item = nullptr; // nullptr for the root
    NNode* parent = nullptr;
    std::vector<NNode*> children;
    std::array<QByteArray, TREE_COUNT> names;  // as they are stored
    std::array<quint32, TREE_COUNT> sectors{}; // where the data starts, for directories in each tree
    std::array<quint64, TREE_COUNT> sizes{};
    std::array<quint16, TREE_COUNT> numbers{}; // of a directory in the path table
    QByteArray longFields;                     // the Rock Ridge fields that do not fit into the record
    quint32 longSector = 0;
    quint32 longOffset = 0;

    [[nodiscard]] bool IsDirectory() const
    {
        return !this->item || this->item->isDirectory;
    }
};

quint32 CountSectors(quint64 size)
{
    return static_cast<quint32>((size + SECTOR - 1) / SECTOR);
}

// Numbers are stored twice, in both byte orders.
template <typename TNumber>
void AddBoth(NByteBuilder& builder, TNumber value)
{
    builder.AddLe(value);
    builder.AddBe(value);
}

void AddText(NByteBuilder& builder, const QByteArray& text, qsizetype size, bool isWide)
{
    QByteArray field(size, isWide ? '\0' : ' ');
    for(qsizetype index = 0; index < text.size() && (index + 1) * (isWide ? 2 : 1) <= size; index++)
    {
        field[isWide ? index * 2 + 1 : index] = text.at(index);
    }
    builder.AddBytes(field);
}

QByteArray MakeTime(const QDateTime& modified)
{
    constexpr int FIRST_YEAR = 1900;
    const QDateTime time = modified.toUTC();
    QByteArray bytes(7, '\0');
    if(time.isValid() && time.date().year() >= FIRST_YEAR && time.date().year() <= FIRST_YEAR + 255)
    {
        bytes[0] = static_cast<char>(time.date().year() - FIRST_YEAR);
        bytes[1] = static_cast<char>(time.date().month());
        bytes[2] = static_cast<char>(time.date().day());
        bytes[3] = static_cast<char>(time.time().hour());
        bytes[4] = static_cast<char>(time.time().minute());
        bytes[5] = static_cast<char>(time.time().second());
    }
    return bytes;
}

QByteArray MakeField(const char* id, const QByteArray& data)
{
    constexpr qsizetype HEADER_SIZE = 4;
    constexpr char VERSION = 1;
    return QByteArray(id, 2) + static_cast<char>(data.size() + HEADER_SIZE) + VERSION + data;
}

template <typename TNumber>
QByteArray MakeBoth(TNumber value)
{
    NByteBuilder builder;
    AddBoth(builder, value);
    return QByteArray(reinterpret_cast<const char*>(builder.GetBytes().data()), static_cast<qsizetype>(builder.GetBytes().size()));
}

// Permissions and time, which always fit into the record
QByteArray MakeShortFields(const NNode& node)
{
    constexpr char HAS_MODIFIED = 2;
    const bool isLink = node.item && node.item->IsLink();
    const bool isExecutable = node.item && node.item->isExecutable;
    const quint32 mode = node.IsDirectory() ? MODE_DIRECTORY : isLink     ? MODE_LINK
                                                           : isExecutable ? MODE_EXECUTABLE
                                                                          : MODE_FILE;
    const quint32 linkCount = 1;
    const quint32 owner = 0;
    const QByteArray time = node.item ? MakeTime(node.item->modified) : QByteArray(7, '\0');
    const QByteArray fields = MakeField("PX", MakeBoth(mode) + MakeBoth(linkCount) + MakeBoth(owner) + MakeBoth(owner)) + MakeField("TF", HAS_MODIFIED + time);
    return fields;
}

// The real name and the target of a link
QByteArray MakeLongFields(const NPackItem& item)
{
    constexpr char CONTINUES = 1;
    QByteArray fields;
    const QByteArray name = item.path.section(QLatin1Char('/'), -1).toUtf8();
    for(qsizetype pos = 0; pos < name.size(); pos += MAX_FIELD)
    {
        const QByteArray part = name.mid(pos, MAX_FIELD);
        const char flags = pos + part.size() < name.size() ? CONTINUES : 0;
        fields += MakeField("NM", flags + part);
    }
    if(item.IsLink())
    {
        constexpr char IS_CURRENT = 2;
        constexpr char IS_PARENT = 4;
        constexpr char IS_ROOT = 8;
        QList<QByteArray> components;
        const QStringList parts = item.linkTarget.split(QLatin1Char('/'));
        for(qsizetype index = 0; index < parts.size(); index++)
        {
            const QByteArray part = parts.at(index).toUtf8();
            const char flags = part.isEmpty() && index == 0 ? IS_ROOT : part == "." ? IS_CURRENT
                                                                    : part == ".."  ? IS_PARENT
                                                                                    : 0;
            if(part.isEmpty() && index > 0)
            {
                continue;
            }
            if(part.size() > static_cast<qsizetype>(MAX_FIELD) - 3)
            {
                ThrowUnsupported(item.path);
            }
            components << (flags != 0 ? QByteArray(1, flags) + '\0' : QByteArray(1, '\0') + static_cast<char>(part.size()) + part);
        }
        QByteArray data;
        for(const QByteArray& component : components)
        {
            if(data.size() + component.size() >= static_cast<qsizetype>(MAX_FIELD))
            {
                fields += MakeField("SL", CONTINUES + data);
                data.clear();
            }
            data += component;
        }
        fields += MakeField("SL", '\0' + data);
    }
    if(fields.size() > static_cast<qsizetype>(SECTOR))
    {
        ThrowUnsupported(item.path);
    }
    return fields;
}

class NIsoBuilder final
{
public:
    NIsoBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : input(input)
        , out(out)
    {
        this->directories.push_back(AddNode(nullptr, nullptr));
        QHash<QString, NNode*> folders{ { QString(), this->directories.front() } };
        for(const NPackItem& item : job.items)
        {
            NNode* parent = folders.value(item.path.section(QLatin1Char('/'), 0, -2));
            if(!parent)
            {
                ThrowUnsupported(item.path);
            }
            NNode* node = AddNode(&item, parent);
            if(item.isDirectory)
            {
                folders.insert(item.path, node);
            }
        }
    }

    void Run()
    {
        SetNames();
        Arrange();
        WriteDescriptors();
        WriteTables();
        WriteDirectories();
        WriteFiles();
    }

private:
    NNode* AddNode(const NPackItem* item, NNode* parent)
    {
        this->nodes.push_back(std::make_unique<NNode>());
        NNode* node = this->nodes.back().get();
        node->item = item;
        node->parent = parent ? parent : node; // the root is its own parent
        if(parent)
        {
            parent->children.push_back(node);
        }
        return node;
    }

    // Letters and digits, up to 8 of them and 3 more after the dot. Other systems than Windows and Unix see these names.
    static QByteArray MakePlainName(const QString& name, bool isDirectory, QSet<QByteArray>& used)
    {
        constexpr qsizetype MAX_BASE = 8;
        constexpr qsizetype MAX_EXTENSION = 3;
        const auto clean = [](const QString& text, qsizetype size)
        {
            QByteArray result = text.left(size).toUpper().toLatin1();
            for(char& letter : result)
            {
                const bool isAllowed = (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9');
                letter = isAllowed ? letter : '_';
            }
            return result;
        };
        const qsizetype dot = isDirectory ? -1 : name.lastIndexOf(QLatin1Char('.'));
        const QByteArray base = clean(dot > 0 ? name.left(dot) : name, MAX_BASE);
        const QByteArray end = isDirectory ? QByteArray() : '.' + (dot > 0 ? clean(name.mid(dot + 1), MAX_EXTENSION) : QByteArray()) + ";1";
        QByteArray result = base + end;
        for(int number = 1; used.contains(result); number++)
        {
            const QByteArray digits = QByteArray::number(number);
            result = base.left(MAX_BASE - digits.size()) + digits + end;
        }
        used.insert(result);
        return result;
    }

    static QByteArray MakeJolietName(const QString& name, QSet<QByteArray>& used)
    {
        constexpr qsizetype MAX_LETTERS = 103; // fits into a record, and the usual systems can read it
        QString cleanName = name;
        for(QChar& letter : cleanName)
        {
            const bool isForbidden = letter.unicode() < 0x20 || QLatin1StringView("*/:;?\\").contains(letter);
            letter = isForbidden ? QLatin1Char('_') : letter;
        }
        const qsizetype dot = cleanName.lastIndexOf(QLatin1Char('.'));
        const QString end = dot > 0 && cleanName.size() - dot <= MAX_LETTERS / 2 ? cleanName.mid(dot) : QString();
        const QString base = cleanName.chopped(end.size());
        QString result = base.left(MAX_LETTERS - end.size()) + end;
        for(int number = 1; used.contains(result.toCaseFolded().toUtf8()); number++)
        {
            const QString digits = QStringLiteral("~%1").arg(number);
            result = base.left(MAX_LETTERS - end.size() - digits.size()) + digits + end;
        }
        used.insert(result.toCaseFolded().toUtf8());
        QByteArray bytes(result.size() * 2, Qt::Uninitialized);
        qToBigEndian<char16_t>(result.utf16(), result.size(), bytes.data());
        return bytes;
    }

    void SetNames()
    {
        // The list grows while it is walked, so it is in the order that the path table needs.
        for(size_t index = 0; index < this->directories.size(); index++)
        {
            NNode& directory = *this->directories[index];
            std::array<QSet<QByteArray>, TREE_COUNT> used;
            for(NNode* child : directory.children)
            {
                const QString name = child->item->path.section(QLatin1Char('/'), -1);
                child->names[PLAIN] = MakePlainName(name, child->IsDirectory(), used[PLAIN]);
                child->names[JOLIET] = MakeJolietName(name, used[JOLIET]);
                child->longFields = MakeLongFields(*child->item);
            }
            std::ranges::sort(directory.children, {}, [](const NNode* node)
                              {
                                  return node->names[PLAIN];
                              });
            std::ranges::copy_if(directory.children, std::back_inserter(this->directories), &NNode::IsDirectory);
        }
        if(this->directories.size() > std::numeric_limits<quint16>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        for(const size_t tree : { PLAIN, JOLIET })
        {
            std::vector<NNode*>& order = this->orders[tree];
            order.push_back(this->directories.front());
            for(size_t index = 0; index < order.size(); index++)
            {
                order[index]->numbers[tree] = static_cast<quint16>(index + 1);
                const std::vector<NNode*> children = GetChildren(*order[index], tree);
                std::ranges::copy_if(children, std::back_inserter(order), &NNode::IsDirectory);
            }
        }
        // The fields of the root say that Rock Ridge is used.
        this->directories.front()->longFields = MakeField("ER", QByteArray("\x0A\0\0\x01", 4) + "RRIP_1991A");
    }

    [[nodiscard]] static std::vector<NNode*> GetChildren(const NNode& directory, size_t tree)
    {
        std::vector<NNode*> children = directory.children;
        std::ranges::sort(children, {}, [tree](const NNode* node)
                          {
                              return node->names[tree];
                          });
        return children;
    }

    // name: replaces the name for the entries of a directory itself and its parent
    [[nodiscard]] static std::vector<quint8> MakeRecord(const NNode& node, size_t tree, const QByteArray& name, bool isStart, quint32 sector, quint64 size, bool hasMore)
    {
        constexpr quint16 VOLUME = 1;
        NByteBuilder record;
        record.AddU8(0); // the size comes later
        record.AddU8(0);
        AddBoth(record, sector);
        AddBoth(record, static_cast<quint32>(size));
        record.AddBytes(node.item ? MakeTime(node.item->modified) : QByteArray(7, '\0'));
        record.AddU8(static_cast<quint8>((node.IsDirectory() ? FLAG_DIRECTORY : 0) | (hasMore ? FLAG_MORE_EXTENTS : 0)));
        record.AddLe(quint16{ 0 });
        AddBoth(record, VOLUME);
        record.AddU8(static_cast<quint8>(name.size()));
        record.AddBytes(name);
        record.Pad(2);
        if(tree == PLAIN)
        {
            const bool isSelfOrParent = name.size() == 1 && name.at(0) <= 1;
            if(isStart)
            {
                record.AddBytes(MakeField("SP", QByteArray("\xBE\xEF\0", 3)));
            }
            record.AddBytes(MakeShortFields(node));
            if(!node.longFields.isEmpty() && (!isSelfOrParent || isStart))
            {
                const bool isShort = record.GetBytes().size() + static_cast<size_t>(node.longFields.size()) < MAX_RECORD;
                record.AddBytes(isShort ? node.longFields : MakeField("CE", MakeBoth(node.longSector) + MakeBoth(node.longOffset) + MakeBoth(static_cast<quint32>(node.longFields.size()))));
            }
            record.Pad(2);
        }
        std::vector<quint8> bytes = record.GetBytes();
        bytes[0] = static_cast<quint8>(bytes.size());
        return bytes;
    }

    [[nodiscard]] std::vector<quint8> MakeDirectory(const NNode& directory, size_t tree) const
    {
        NByteBuilder data;
        const auto add = [&data](const std::vector<quint8>& record)
        {
            if(data.GetBytes().size() % SECTOR + record.size() > SECTOR)
            {
                data.Pad(SECTOR); // records do not cross sectors
            }
            data.AddBytes(record);
        };
        const NNode& parent = *directory.parent;
        add(MakeRecord(directory, tree, QByteArray(1, '\0'), !directory.item, directory.sectors[tree], directory.sizes[tree], false));
        add(MakeRecord(parent, tree, QByteArray(1, '\1'), false, parent.sectors[tree], parent.sizes[tree], false));
        for(const NNode* child : GetChildren(directory, tree))
        {
            if(child->IsDirectory())
            {
                add(MakeRecord(*child, tree, child->names[tree], false, child->sectors[tree], child->sizes[tree], false));
                continue;
            }
            quint64 left = GetFileSize(*child);
            quint32 sector = child->sectors[PLAIN];
            do
            {
                const quint64 size = std::min(left, MAX_EXTENT);
                left -= size;
                add(MakeRecord(*child, tree, child->names[tree], false, sector, size, left > 0));
                sector += CountSectors(size);
            } while(left > 0);
        }
        data.Pad(SECTOR);
        const std::vector<quint8> bytes = data.GetBytes();
        return bytes;
    }

    [[nodiscard]] static quint64 GetFileSize(const NNode& node)
    {
        const quint64 size = node.item->IsLink() ? 0 : NPackInput::GetSize(*node.item); // the target is in the record
        return size;
    }

    [[nodiscard]] std::vector<quint8> MakeTable(size_t tree, bool isBigEndian) const
    {
        NByteBuilder table;
        for(const NNode* directory : this->orders[tree])
        {
            const QByteArray name = directory->item ? directory->names[tree] : QByteArray(1, '\0');
            const quint16 parent = directory->parent->numbers[tree];
            table.AddU8(static_cast<quint8>(name.size()));
            table.AddU8(0);
            if(isBigEndian)
            {
                table.AddBe(directory->sectors[tree]);
                table.AddBe(parent);
            }
            else
            {
                table.AddLe(directory->sectors[tree]);
                table.AddLe(parent);
            }
            table.AddBytes(name);
            table.Pad(2);
        }
        const std::vector<quint8> bytes = table.GetBytes();
        return bytes;
    }

    // Decides where everything goes. The sizes do not depend on the sectors.
    void Arrange()
    {
        quint64 next = FIRST_FREE;
        const auto take = [&next](quint64 size)
        {
            const quint64 sector = next;
            next += (size + SECTOR - 1) / SECTOR;
            if(next > std::numeric_limits<quint32>::max())
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            return static_cast<quint32>(sector);
        };
        for(const size_t tree : { PLAIN, JOLIET })
        {
            this->tableSizes[tree] = static_cast<quint32>(MakeTable(tree, false).size());
            for(quint32& sector : this->tableSectors[tree])
            {
                sector = take(this->tableSizes[tree]);
            }
        }
        for(const size_t tree : { PLAIN, JOLIET })
        {
            for(NNode* directory : this->directories)
            {
                directory->sizes[tree] = MakeDirectory(*directory, tree).size();
                directory->sectors[tree] = take(directory->sizes[tree]);
            }
        }
        this->longSector = static_cast<quint32>(next);
        for(const auto& node : this->nodes)
        {
            const size_t size = static_cast<size_t>(node->longFields.size());
            if(this->longFields.GetBytes().size() % SECTOR + size > SECTOR)
            {
                this->longFields.Pad(SECTOR);
            }
            node->longSector = this->longSector + static_cast<quint32>(this->longFields.GetBytes().size() / SECTOR);
            node->longOffset = static_cast<quint32>(this->longFields.GetBytes().size() % SECTOR);
            this->longFields.AddBytes(node->longFields);
        }
        this->longFields.Pad(SECTOR);
        static_cast<void>(take(this->longFields.GetBytes().size()));
        for(const auto& node : this->nodes)
        {
            if(!node->IsDirectory())
            {
                node->sectors[PLAIN] = take(GetFileSize(*node));
            }
        }
        this->sectorCount = static_cast<quint32>(next);
    }

    void WriteDescriptors()
    {
        constexpr quint8 KIND_PRIMARY = 1;
        constexpr quint8 KIND_SUPPLEMENTARY = 2;
        constexpr quint8 KIND_END = 255;
        const QByteArray start = QByteArrayLiteral("CD001\x01");
        this->out.Write(std::vector<quint8>(FIRST_DESCRIPTOR * SECTOR));
        for(const size_t tree : { PLAIN, JOLIET })
        {
            const bool isWide = tree == JOLIET;
            const NNode& root = *this->directories.front();
            NByteBuilder block;
            block.AddU8(isWide ? KIND_SUPPLEMENTARY : KIND_PRIMARY);
            block.AddBytes(start);
            block.AddU8(0);
            AddText(block, {}, 32, isWide);
            AddText(block, QByteArrayLiteral("NOADZIP"), 32, isWide);
            block.AddLe(quint64{ 0 });
            AddBoth(block, this->sectorCount);
            block.AddBytes((isWide ? QByteArrayLiteral("%/E") : QByteArray()).leftJustified(32, '\0'));
            AddBoth(block, quint16{ 1 }); // discs in the set
            AddBoth(block, quint16{ 1 }); // number of this disc
            AddBoth(block, static_cast<quint16>(SECTOR));
            AddBoth(block, this->tableSizes[tree]);
            block.AddLe(this->tableSectors[tree][0]);
            block.AddLe(quint32{ 0 });
            block.AddBe(this->tableSectors[tree][1]);
            block.AddBe(quint32{ 0 });
            // The descriptor has only room for the fixed part.
            const std::vector<quint8> record = MakeRecord(root, JOLIET, QByteArray(1, '\0'), false, root.sectors[tree], root.sizes[tree], false);
            block.AddBytes(record);
            AddText(block, {}, 128 * 4, isWide); // set, publisher, preparer, application
            AddText(block, {}, 37 * 3, isWide);  // files with notes
            const QByteArray noTime = QByteArray(16, '0') + '\0';
            block.AddBytes(noTime + noTime + noTime + noTime);
            block.AddU8(1);
            block.Pad(SECTOR);
            this->out.Write(block.GetBytes());
        }
        NByteBuilder end;
        end.AddU8(KIND_END);
        end.AddBytes(start);
        end.Pad(SECTOR);
        this->out.Write(end.GetBytes());
    }

    void WriteTables()
    {
        for(const size_t tree : { PLAIN, JOLIET })
        {
            for(const bool isBigEndian : { false, true })
            {
                NByteBuilder table;
                table.AddBytes(MakeTable(tree, isBigEndian));
                table.Pad(SECTOR);
                this->out.Write(table.GetBytes());
            }
        }
    }

    void WriteDirectories()
    {
        for(const size_t tree : { PLAIN, JOLIET })
        {
            for(const NNode* directory : this->directories)
            {
                this->out.Write(MakeDirectory(*directory, tree));
            }
        }
        this->out.Write(this->longFields.GetBytes());
    }

    void WriteFiles()
    {
        constexpr size_t BUFFER_SIZE = 1024 * 1024;
        std::vector<quint8> buffer(BUFFER_SIZE);
        for(const auto& node : this->nodes)
        {
            quint64 left = node->IsDirectory() ? 0 : GetFileSize(*node);
            if(left == 0)
            {
                continue;
            }
            const NSourcePtr source = this->input.Open(*node->item);
            while(left > 0)
            {
                const size_t count = static_cast<size_t>(std::min<quint64>(left, BUFFER_SIZE));
                source->ReadExact(buffer.data(), count);
                this->out.Write(buffer.data(), count);
                this->input.GetMonitor().Advance(count);
                left -= count;
            }
            const std::vector<quint8> rest((SECTOR - this->out.GetPos() % SECTOR) % SECTOR);
            this->out.Write(rest);
        }
    }

    const NPackInput& input;
    NFileWriter& out;
    std::vector<std::unique_ptr<NNode>> nodes;          // the root first
    std::vector<NNode*> directories;                    // the root first, parents before their children
    std::array<std::vector<NNode*>, TREE_COUNT> orders; // the directories as in the path tables
    std::array<quint32, TREE_COUNT> tableSizes{};
    std::array<std::array<quint32, 2>, TREE_COUNT> tableSectors{}; // for both byte orders
    NByteBuilder longFields;
    quint32 longSector = 0;
    quint32 sectorCount = 0;
};

}

QStringList NIsoWriter::GetSuffixes() const
{
    return { QStringLiteral("iso") };
}

bool NIsoWriter::CanPackMany() const
{
    return true;
}

bool NIsoWriter::CanEncrypt() const
{
    return false;
}

void NIsoWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NIsoBuilder(job, input, out).Run();
}

}
