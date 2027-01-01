#include "NWimWriter.h"

#include <QCryptographicHash>
#include <QHash>
#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NLzxBlock.h"
#include "NOrderedPool.h"
#include "NTimeEncoder.h"
#include "NWimResource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HEADER_SIZE = 208;
constexpr quint32 VERSION = 0x00010D00;
constexpr size_t ALIGNMENT = 8;
constexpr quint64 PART_SIZE = 1024 * 1024; // the chunks are small, so one thread takes many of them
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

QByteArray GetHash(std::span<const quint8> data)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha1);
    return hash;
}

// Appends the packed chunks of the data to bytes, and where each of them ends to ends.
void PackChunks(std::span<const quint8> data, NPackLevel level, std::vector<quint8>& bytes, std::vector<quint64>& ends)
{
    for(size_t pos = 0; pos < data.size(); pos += NLzxBlock::MAX_SIZE)
    {
        const std::span<const quint8> chunk = data.subspan(pos, std::min(NLzxBlock::MAX_SIZE, data.size() - pos));
        const std::vector<quint8> packed = NLzxBlock::Pack(chunk, level);
        // A chunk that does not get smaller is stored.
        const std::span<const quint8> result = packed.empty() ? chunk : std::span<const quint8>(packed);
        bytes.insert(bytes.end(), result.begin(), result.end());
        ends.push_back(bytes.size());
    }
}

// The table in front of the chunks. It leaves out the first chunk, which is always at 0.
size_t GetTableSize(quint64 size)
{
    const quint64 chunkCount = (size + NLzxBlock::MAX_SIZE - 1) / NLzxBlock::MAX_SIZE;
    const size_t width = size > std::numeric_limits<quint32>::max() ? sizeof(quint64) : sizeof(quint32);
    return static_cast<size_t>(chunkCount - 1) * width;
}

std::vector<quint8> MakeChunkTable(quint64 size, std::span<const quint64> ends)
{
    NByteBuilder builder;
    for(const quint64 end : ends.first(ends.size() - 1))
    {
        if(size > std::numeric_limits<quint32>::max())
        {
            builder.AddLe(end);
        }
        else
        {
            builder.AddLe(static_cast<quint32>(end));
        }
    }
    const std::vector<quint8> bytes = builder.GetBytes();
    return bytes;
}

// Returns no bytes if the data does not get smaller.
std::vector<quint8> PackAll(std::span<const quint8> data, NPackLevel level)
{
    std::vector<quint8> chunks;
    std::vector<quint64> ends;
    PackChunks(data, level, chunks, ends);
    std::vector<quint8> bytes = MakeChunkTable(data.size(), ends);
    bytes.insert(bytes.end(), chunks.begin(), chunks.end());
    if(bytes.size() >= data.size())
    {
        bytes.clear();
    }
    return bytes;
}

class NWimBuilder final
{
public:
    NWimBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
        , pool(std::max(1U, std::thread::hardware_concurrency()))
    {
    }

    void Run()
    {
        this->out.Write(std::vector<quint8>(HEADER_SIZE));
        AddFiles();
        this->pool.Finish();
        const std::vector<quint8> entries = MakeMetadata();
        const QByteArray hash = GetHash(entries);
        NWimResource metadata = WriteData(entries, PackAll(entries, this->job.level));
        metadata.flags |= NWimResource::FLAG_METADATA;
        NWimResource table = WriteData(MakeTable(metadata, hash), {});
        table.flags |= NWimResource::FLAG_METADATA;
        const NWimResource notes = WriteData(MakeNotes(), {});
        WriteHeader(table, notes);
    }

private:
    [[nodiscard]] NNode* AddNode(const NPackItem* item)
    {
        this->nodes.push_back(std::make_unique<NNode>());
        this->nodes.back()->item = item;
        return this->nodes.back().get();
    }

    void AddFiles()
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
                this->pool.Add([this, node, &item, size]
                               {
                                   const QByteArray data = MakeLinkData(item.linkTarget);
                                   NOrderedPool::NStep step = Pack(*node, { data.begin(), data.end() }, size);
                                   return step;
                               });
            }
            else if(size > PART_SIZE)
            {
                AddLargeFile(*node, size, sizes.value(size) > 1);
            }
            else if(size > 0)
            {
                // Opening many small files takes long, so each thread opens its own.
                this->pool.Add([this, node, &item, size]
                               {
                                   std::vector<quint8> data(static_cast<size_t>(size));
                                   this->input.Open(item)->ReadExact(data.data(), data.size());
                                   NOrderedPool::NStep step = Pack(*node, std::move(data), size);
                                   return step;
                               });
            }
        }
    }

    // Runs on several threads.
    [[nodiscard]] NOrderedPool::NStep Pack(NNode& node, std::vector<quint8> data, quint64 progress)
    {
        node.hash = GetHash(data);
        std::vector<quint8> packed = PackAll(data, this->job.level);
        this->input.GetMonitor().Advance(progress);
        return [this, &node, data = std::move(data), packed = std::move(packed)]
        {
            NStoredData& known = this->stored[node.hash];
            if(known.useCount++ == 0)
            {
                known.resource = WriteData(data, packed);
            }
        };
    }

    void AddLargeFile(NNode& node, quint64 size, bool canBeKnown)
    {
        std::vector<quint8> buffer(PART_SIZE);
        const auto readParts = [this, &node, size, &buffer](const auto& usePart)
        {
            const NSourcePtr source = this->input.Open(*node.item);
            for(quint64 left = size; left > 0;)
            {
                const std::span<quint8> part = std::span(buffer).first(static_cast<size_t>(std::min(left, PART_SIZE)));
                source->ReadExact(part.data(), part.size());
                usePart(part);
                left -= part.size();
            }
        };
        QCryptographicHash hash(QCryptographicHash::Sha1);
        const auto addToHash = [&hash](std::span<const quint8> part)
        {
            hash.addData(QByteArrayView(part.data(), static_cast<qsizetype>(part.size())));
        };
        if(canBeKnown)
        {
            readParts([this, &addToHash](std::span<const quint8> part)
                      {
                          this->input.GetMonitor().Advance(0);
                          addToHash(part);
                      });
            node.hash = hash.result();
            hash.reset();
            this->pool.Finish(); // now all earlier files are known
            const auto known = this->stored.find(node.hash);
            if(known != this->stored.end())
            {
                known->useCount++;
                this->input.GetMonitor().Advance(size);
                return;
            }
        }

        struct NLargeData
        {
            quint64 offset = 0;
            std::vector<quint64> ends;
        };
        const auto large = std::make_shared<NLargeData>();
        this->pool.AddStep([this, large, size]
                           {
                               large->offset = this->out.GetPos();
                               this->out.Write(std::vector<quint8>(GetTableSize(size)));
                           });
        readParts([this, large, &addToHash](std::span<const quint8> part)
                  {
                      addToHash(part);
                      this->pool.Add([this, large, data = std::vector<quint8>(part.begin(), part.end())]
                                     {
                                         std::vector<quint8> bytes;
                                         std::vector<quint64> ends;
                                         PackChunks(data, this->job.level, bytes, ends);
                                         this->input.GetMonitor().Advance(data.size());
                                         return [this, large, bytes = std::move(bytes), ends = std::move(ends)]
                                         {
                                             const quint64 start = large->ends.empty() ? 0 : large->ends.back();
                                             for(const quint64 end : ends)
                                             {
                                                 large->ends.push_back(start + end);
                                             }
                                             this->out.Write(bytes);
                                         };
                                     });
                  });
        node.hash = hash.result();
        this->pool.AddStep([this, &node, large, size]
                           {
                               NStoredData data;
                               data.useCount = 1;
                               data.resource.offset = large->offset;
                               data.resource.size = size;
                               data.resource.packedSize = this->out.GetPos() - large->offset;
                               data.resource.flags = NWimResource::FLAG_PACKED;
                               if(data.resource.packedSize < size)
                               {
                                   this->out.WriteAt(large->offset, MakeChunkTable(size, large->ends));
                               }
                               else
                               {
                                   StoreAgain(*node.item, data.resource);
                               }
                               this->stored.insert(node.hash, data);
                           });
    }

    // Replaces the packed data of a file that did not get smaller.
    void StoreAgain(const NPackItem& item, NWimResource& resource)
    {
        resource.packedSize = resource.size;
        resource.flags = 0;
        std::vector<quint8> buffer(PART_SIZE);
        const NSourcePtr source = this->input.Open(item);
        for(quint64 pos = 0; pos < resource.size;)
        {
            const std::span<quint8> part = std::span(buffer).first(static_cast<size_t>(std::min(resource.size - pos, PART_SIZE)));
            source->ReadExact(part.data(), part.size());
            this->out.WriteAt(resource.offset + pos, part);
            pos += part.size();
        }
    }

    // packed: empty if the data did not get smaller
    [[nodiscard]] NWimResource WriteData(const std::vector<quint8>& data, const std::vector<quint8>& packed)
    {
        NWimResource resource;
        resource.offset = this->out.GetPos();
        resource.size = data.size();
        resource.packedSize = packed.empty() ? data.size() : packed.size();
        resource.flags = packed.empty() ? 0 : NWimResource::FLAG_PACKED;
        this->out.Write(packed.empty() ? data : packed);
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
        constexpr quint32 FLAG_PACKED = 0x00000002;
        constexpr quint32 FLAG_LZX = 0x00040000;
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("MSWIM\0\0\0"));
        header.AddLe(HEADER_SIZE);
        header.AddLe(VERSION);
        header.AddLe(FLAG_PACKED | FLAG_LZX);
        header.AddLe(static_cast<quint32>(NLzxBlock::MAX_SIZE));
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
    NOrderedPool pool;                         // the last member, because its threads use the others
};

}

QStringList NWimWriter::GetSuffixes() const
{
    return { QStringLiteral("wim"), QStringLiteral("swm"), QStringLiteral("esd") };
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
