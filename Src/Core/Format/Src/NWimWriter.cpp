#include "NWimWriter.h"

#include <QCryptographicHash>
#include <QHash>
#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NTimeEncoder.h"
#include "NWimResource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HEADER_SIZE = 208;
constexpr quint32 VERSION = 0x00010D00;
constexpr size_t ALIGNMENT = 8;
constexpr qsizetype HASH_SIZE = 20;
constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint32 ATTRIBUTE_ARCHIVE = 0x20;
constexpr quint32 ATTRIBUTE_REPARSE = 0x400;
constexpr quint32 TAG_SYMLINK = 0xA000000C;

struct NStoredData
{
    NWimResource resource;
    quint32 useCount = 0;
};

struct NNode
{
    const NPackItem* item = nullptr; // nullptr for the root
    std::vector<NNode*> children;
    QByteArray hash = QByteArray(HASH_SIZE, '\0');
};

QByteArray ToUtf16(const QString& text)
{
    QByteArray bytes(text.size() * 2, Qt::Uninitialized);
    qToLittleEndian<char16_t>(text.utf16(), text.size(), bytes.data());
    return bytes;
}

// Where the target of a link is stored on Windows
QByteArray MakeLinkData(const QString& target)
{
    constexpr quint32 IS_RELATIVE = 1;
    const QByteArray text = ToUtf16(QString(target).replace(QLatin1Char('/'), QLatin1Char('\\')));
    if(text.size() * 2 > std::numeric_limits<quint16>::max())
    {
        ThrowUnsupported(target);
    }
    const quint16 size = static_cast<quint16>(text.size());
    const bool isAbsolute = target.startsWith(QLatin1Char('/')) || target.mid(1, 1) == QLatin1StringView(":");
    NByteBuilder builder;
    builder.AddLe(quint16{ 0 });
    builder.AddLe(size);
    builder.AddLe(size);
    builder.AddLe(size);
    builder.AddLe(isAbsolute ? 0 : IS_RELATIVE);
    builder.AddBytes(text + text);
    return QByteArray(reinterpret_cast<const char*>(builder.GetBytes().data()), static_cast<qsizetype>(builder.GetBytes().size()));
}

void AddResource(NByteBuilder& builder, const NWimResource& resource)
{
    builder.AddLe(resource.packedSize | (quint64{ resource.flags } << 56));
    builder.AddLe(resource.offset);
    builder.AddLe(resource.size);
}

class NWimBuilder final
{
public:
    NWimBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
    {
    }

    void Run()
    {
        this->out.Write(std::vector<quint8>(HEADER_SIZE));
        WriteFiles();
        const std::vector<quint8> entries = MakeMetadata();
        const QByteArray hash = QCryptographicHash::hash(QByteArrayView(entries.data(), static_cast<qsizetype>(entries.size())), QCryptographicHash::Sha1);
        const NWimResource metadata = WriteData(entries, NWimResource::FLAG_METADATA);
        const NWimResource table = WriteData(MakeTable(metadata, hash), NWimResource::FLAG_METADATA);
        const NWimResource notes = WriteData(MakeNotes(), 0);
        WriteHeader(table, notes);
    }

private:
    [[nodiscard]] NNode* AddNode(const NPackItem* item)
    {
        this->nodes.push_back(std::make_unique<NNode>());
        this->nodes.back()->item = item;
        return this->nodes.back().get();
    }

    void WriteFiles()
    {
        // Files with a size of their own cannot be the same as another one, so they are only read once.
        QHash<quint64, int> sizes;
        for(const NPackItem& item : this->job.items)
        {
            sizes[NPackInput::GetSize(item)]++;
        }
        QHash<QString, NNode*> folders{ { QString(), AddNode(nullptr) } };
        for(const NPackItem& item : this->job.items)
        {
            NNode* parent = folders.value(item.path.section(QLatin1Char('/'), 0, -2));
            if(!parent)
            {
                ThrowUnsupported(item.path);
            }
            NNode* node = AddNode(&item);
            parent->children.push_back(node);
            const quint64 size = NPackInput::GetSize(item);
            if(item.isDirectory)
            {
                folders.insert(item.path, node);
            }
            else if(item.IsLink())
            {
                const QByteArray data = MakeLinkData(item.linkTarget);
                node->hash = QCryptographicHash::hash(data, QCryptographicHash::Sha1);
                NStoredData& stored = this->stored[node->hash];
                if(stored.useCount++ == 0)
                {
                    stored.resource = WriteData(std::vector<quint8>(data.begin(), data.end()), 0);
                }
                this->input.GetMonitor().Advance(size);
            }
            else if(size > 0)
            {
                node->hash = WriteFile(item, size, sizes.value(size) > 1);
            }
        }
    }

    [[nodiscard]] QByteArray WriteFile(const NPackItem& item, quint64 size, bool canBeKnown)
    {
        if(canBeKnown)
        {
            const QByteArray hash = ReadFile(item, size, false);
            const auto known = this->stored.find(hash);
            if(known != this->stored.end())
            {
                known->useCount++;
                this->input.GetMonitor().Advance(size);
                return hash;
            }
        }
        NStoredData data;
        data.useCount = 1;
        data.resource.offset = this->out.GetPos();
        data.resource.size = size;
        data.resource.packedSize = size;
        const QByteArray hash = ReadFile(item, size, true);
        this->stored.insert(hash, data);
        return hash;
    }

    // Returns the SHA-1 of the data.
    [[nodiscard]] QByteArray ReadFile(const NPackItem& item, quint64 size, bool isWritten)
    {
        constexpr size_t BUFFER_SIZE = 1024 * 1024;
        std::vector<quint8> buffer(static_cast<size_t>(std::min<quint64>(size, BUFFER_SIZE)));
        QCryptographicHash hash(QCryptographicHash::Sha1);
        const NSourcePtr source = this->input.Open(item);
        for(quint64 left = size; left > 0;)
        {
            const size_t count = static_cast<size_t>(std::min<quint64>(left, buffer.size()));
            source->ReadExact(buffer.data(), count);
            hash.addData(QByteArrayView(buffer.data(), static_cast<qsizetype>(count)));
            if(isWritten)
            {
                this->out.Write(buffer.data(), count);
                this->input.GetMonitor().Advance(count);
            }
            left -= count;
        }
        const QByteArray digest = hash.result();
        return digest;
    }

    [[nodiscard]] NWimResource WriteData(const std::vector<quint8>& data, quint8 flags)
    {
        NWimResource resource;
        resource.offset = this->out.GetPos();
        resource.size = data.size();
        resource.packedSize = data.size();
        resource.flags = flags;
        this->out.Write(data);
        return resource;
    }

    // The size of the entry of a file or folder
    [[nodiscard]] static quint64 GetEntrySize(const NNode& node)
    {
        constexpr quint64 FIXED_SIZE = 102;
        const quint64 letters = node.item ? static_cast<quint64>(node.item->path.section(QLatin1Char('/'), -1).size()) : 0;
        const quint64 size = FIXED_SIZE + (letters > 0 ? (letters + 1) * 2 : 0);
        return (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }

    static void AddEntry(NByteBuilder& builder, const NNode& node, quint64 childOffset)
    {
        constexpr quint32 NO_SECURITY = 0xFFFFFFFF;
        constexpr quint32 KEEP_TARGET = 0x00010000; // the target was not changed
        const bool isLink = node.item && node.item->IsLink();
        const bool isDirectory = !node.item || node.item->isDirectory;
        const quint64 time = node.item ? NTimeEncoder::ToFileTime(node.item->modified) : 0;
        const QByteArray name = node.item ? ToUtf16(node.item->path.section(QLatin1Char('/'), -1)) : QByteArray();
        builder.AddLe(GetEntrySize(node));
        builder.AddLe(isLink ? ATTRIBUTE_REPARSE : isDirectory ? ATTRIBUTE_DIRECTORY
                                                               : ATTRIBUTE_ARCHIVE);
        builder.AddLe(NO_SECURITY);
        builder.AddLe(childOffset);
        builder.AddLe(quint64{ 0 });
        builder.AddLe(quint64{ 0 });
        builder.AddLe(time); // created
        builder.AddLe(time); // read
        builder.AddLe(time);
        builder.AddBytes(node.hash);
        builder.AddLe(quint32{ 0 });
        builder.AddLe(isLink ? TAG_SYMLINK : 0);
        builder.AddLe(isLink ? KEEP_TARGET : 0);
        builder.AddLe(quint16{ 0 }); // named streams
        builder.AddLe(quint16{ 0 }); // short name
        builder.AddLe(static_cast<quint16>(name.size()));
        builder.AddBytes(name);
        if(!name.isEmpty())
        {
            builder.AddLe(quint16{ 0 });
        }
        builder.Pad(ALIGNMENT);
    }

    [[nodiscard]] std::vector<quint8> MakeMetadata() const
    {
        NByteBuilder builder;
        builder.AddLe(quint32{ ALIGNMENT }); // no security data
        builder.AddLe(quint32{ 0 });

        // A list of its entries for each folder, one list after another. The root is alone in the first one.
        std::vector<const NNode*> folders{ this->nodes.front().get() };
        quint64 next = builder.GetBytes().size() + GetEntrySize(*folders.front()) + ALIGNMENT;
        const auto takeList = [&next, &folders](const NNode& node) -> quint64
        {
            if(node.item && !node.item->isDirectory)
            {
                return 0;
            }
            const quint64 offset = next;
            for(const NNode* child : node.children)
            {
                next += GetEntrySize(*child);
            }
            next += ALIGNMENT;
            if(node.item)
            {
                folders.push_back(&node);
            }
            return offset;
        };
        AddEntry(builder, *folders.front(), takeList(*folders.front()));
        builder.AddLe(quint64{ 0 });
        for(size_t index = 0; index < folders.size(); index++)
        {
            const std::vector<NNode*>& children = folders[index]->children;
            for(const NNode* child : children)
            {
                AddEntry(builder, *child, takeList(*child));
            }
            builder.AddLe(quint64{ 0 });
        }
        const std::vector<quint8> bytes = builder.GetBytes();
        return bytes;
    }

    [[nodiscard]] std::vector<quint8> MakeTable(const NWimResource& metadata, const QByteArray& metadataHash) const
    {
        constexpr quint16 PART = 1;
        NByteBuilder builder;
        const auto add = [&builder](const NWimResource& resource, quint32 useCount, const QByteArray& hash)
        {
            AddResource(builder, resource);
            builder.AddLe(PART);
            builder.AddLe(useCount);
            builder.AddBytes(hash);
        };
        for(auto iterator = this->stored.cbegin(); iterator != this->stored.cend(); ++iterator)
        {
            add(iterator->resource, iterator->useCount, iterator.key());
        }
        add(metadata, 1, metadataHash);
        const std::vector<quint8> bytes = builder.GetBytes();
        return bytes;
    }

    // Every image has a description in XML.
    [[nodiscard]] std::vector<quint8> MakeNotes() const
    {
        quint64 folderCount = 0;
        quint64 totalSize = 0;
        for(const NPackItem& item : this->job.items)
        {
            folderCount += item.isDirectory ? 1 : 0;
            totalSize += NPackInput::GetSize(item);
        }
        const quint64 now = NTimeEncoder::ToFileTime(QDateTime::currentDateTimeUtc());
        const QString time = QStringLiteral("<HIGHPART>0x%1</HIGHPART><LOWPART>0x%2</LOWPART>").arg(now >> 32, 8, 16, QLatin1Char('0')).arg(now & 0xFFFFFFFF, 8, 16, QLatin1Char('0'));
        const QString text = QStringLiteral("<WIM><TOTALBYTES>%1</TOTALBYTES><IMAGE INDEX=\"1\"><DIRCOUNT>%2</DIRCOUNT><FILECOUNT>%3</FILECOUNT><TOTALBYTES>%4</TOTALBYTES>"
                                            "<CREATIONTIME>%5</CREATIONTIME><LASTMODIFICATIONTIME>%5</LASTMODIFICATIONTIME><NAME>1</NAME></IMAGE></WIM>")
                                 .arg(QString::number(this->out.GetPos()), QString::number(folderCount), QString::number(static_cast<quint64>(this->job.items.size()) - folderCount), QString::number(totalSize), time);
        const QByteArray bytes = ToUtf16(QChar(QChar::ByteOrderMark) + text);
        return std::vector<quint8>(bytes.begin(), bytes.end());
    }

    void WriteHeader(const NWimResource& table, const NWimResource& notes)
    {
        constexpr quint16 PART = 1;
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("MSWIM\0\0\0"));
        header.AddLe(HEADER_SIZE);
        header.AddLe(VERSION);
        header.AddLe(quint32{ 0 }); // not packed
        header.AddLe(quint32{ 0 });
        for(int index = 0; index < 2; index++)
        {
            header.AddLe(static_cast<quint64>(QRandomGenerator::global()->generate64())); // identifies the file
        }
        header.AddLe(PART);
        header.AddLe(PART);
        header.AddLe(quint32{ 1 }); // images
        AddResource(header, table);
        AddResource(header, notes);
        header.Pad(HEADER_SIZE);
        this->out.WriteAt(0, header.GetBytes());
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    std::vector<std::unique_ptr<NNode>> nodes; // the root first
    QHash<QByteArray, NStoredData> stored;     // by the SHA-1 of the data
};

}

QStringList NWimWriter::GetSuffixes() const
{
    return { QStringLiteral("wim") };
}

bool NWimWriter::CanPackMany() const
{
    return true;
}

bool NWimWriter::CanEncrypt() const
{
    return false;
}

void NWimWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NWimBuilder(job, input, out).Run();
}

}
