#include "NWimParser.h"

#include <QFileInfo>

#include "NChecksumSource.h"
#include "NLzmsBlock.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NXpressBlock.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 208;
constexpr qsizetype HASH_SIZE = 20;
constexpr quint64 MAX_METADATA_SIZE = 1024ULL * 1024 * 1024;
constexpr int MAX_DEPTH = 256;

constexpr quint32 FLAG_XPRESS = 0x00020000;
constexpr quint32 FLAG_LZX = 0x00040000;
constexpr quint32 FLAG_LZMS = 0x00080000;
constexpr quint32 FLAG_PACKED = 0x00000002;

constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint32 ATTRIBUTE_REPARSE = 0x400;
constexpr quint32 TAG_JUNCTION = 0xA0000003;
constexpr quint32 TAG_SYMLINK = 0xA000000C;

QByteArray GetMagic()
{
    return QByteArrayLiteral("MSWIM\0\0\0");
}

// partStart: where the part of a split image begins in the joined file
NWimResource ReadResource(NByteParser& parser, quint64 partStart)
{
    constexpr quint64 SIZE_MASK = (1ULL << 56) - 1;
    NWimResource resource;
    const quint64 sizeAndFlags = parser.ReadLe64();
    resource.packedSize = sizeAndFlags & SIZE_MASK;
    resource.flags = static_cast<quint8>(sizeAndFlags >> 56);
    resource.offset = partStart + parser.ReadLe64();
    resource.size = parser.ReadLe64();
    return resource;
}

}

NWimParser::NWimParser(NFileReaderPtr file)
    : file(std::move(file))
    , reader(std::make_unique<NPackedReader>())
{
}

bool NWimParser::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(GetMagic().size())) == GetMagic();
    return isMatch;
}

void NWimParser::AddParts(quint16 partCount)
{
    // "name.swm", "name2.swm", "name3.swm", and so on
    const QFileInfo info(this->file->GetPath());
    for(quint16 number = 2; number <= partCount; number++)
    {
        const QString path = QStringLiteral("%1/%2%3.%4").arg(info.path(), info.completeBaseName(), QString::number(number), info.suffix());
        if(!QFile::exists(path))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QFileInfo(path).fileName());
        }
        this->file->AddPart(path);
    }
}

void NWimParser::ReadHeader(quint64 partStart)
{
    constexpr quint64 GUID_SIZE = 16;
    NByteParser parser(this->file->ReadBlock(partStart, HEADER_SIZE));
    parser.Skip(static_cast<quint64>(GetMagic().size()) + 2 * sizeof(quint32)); // size and version
    const quint32 flags = parser.ReadLe32();
    this->packing.chunkSize = parser.ReadLe32();
    parser.Skip(GUID_SIZE);
    const quint16 partNumber = parser.ReadLe16();
    const quint16 partCount = parser.ReadLe16();
    parser.Skip(sizeof(quint32)); // number of images
    this->resourceTable = ReadResource(parser, partStart);
    if(partCount > 1 && partStart == 0)
    {
        if(partNumber != 1)
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("1"));
        }
        AddParts(partCount);
    }
    if((flags & FLAG_PACKED) != 0)
    {
        quint64 maxSize = 0;
        if((flags & FLAG_XPRESS) != 0)
        {
            this->packing.method = NWimMethod::XPRESS;
            maxSize = NXpressBlock::MAX_SIZE;
        }
        else if((flags & FLAG_LZX) != 0)
        {
            this->packing.method = NWimMethod::LZX;
            maxSize = 2 * 1024 * 1024;
        }
        else if((flags & FLAG_LZMS) != 0)
        {
            this->packing.method = NWimMethod::LZMS;
            maxSize = NLzmsBlock::MAX_SIZE;
        }
        if(!std::has_single_bit(this->packing.chunkSize) || this->packing.chunkSize > maxSize)
        {
            ThrowDamaged();
        }
    }
}

void NWimParser::ReadResources(quint64 partStart)
{
    constexpr quint64 ENTRY_SIZE = 50;
    constexpr quint64 GROUP_MARK = 0x100000000;
    if(this->resourceTable.size > MAX_METADATA_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray data(static_cast<qsizetype>(this->resourceTable.size), Qt::Uninitialized);
    NWimSource(this->file, this->resourceTable, this->packing).ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
    NByteParser parser(data);
    bool wasGroupData = false;
    while(parser.GetLeft() >= ENTRY_SIZE)
    {
        NWimResource resource = ReadResource(parser, partStart);
        parser.Skip(sizeof(quint16) + sizeof(quint32)); // part and number of references
        const QByteArray hash = parser.ReadBytes(HASH_SIZE);
        if((resource.flags & NWimResource::FLAG_SOLID) != 0)
        {
            // The packed data of a solid group comes first, then the files in it.
            const bool isGroupData = resource.size == GROUP_MARK;
            if(isGroupData && !wasGroupData)
            {
                this->solids.push_back(std::make_shared<NWimSolid>());
            }
            wasGroupData = isGroupData;
            if(this->solids.empty())
            {
                ThrowDamaged();
            }
            if(isGroupData)
            {
                this->solids.back()->AddResource(*this->file, resource);
                continue;
            }
            resource.offset -= partStart; // it is a position in the group
            resource.solidIndex = this->solids.size() - 1;
            resource.size = resource.packedSize;
        }
        else
        {
            wasGroupData = false;
        }
        if((resource.flags & NWimResource::FLAG_METADATA) != 0)
        {
            this->images.push_back(resource);
        }
        else
        {
            this->resources.insert(hash, resource);
        }
    }
}

std::optional<NWimParser::NDirectoryItem> NWimParser::ReadItem(NByteParser& parser)
{
    constexpr quint64 MIN_SIZE = 102;
    constexpr quint64 ALIGNMENT = 8;
    const quint64 start = parser.GetPos();
    const quint64 size = parser.ReadLe64();
    if(size <= ALIGNMENT)
    {
        return std::nullopt; // the end of a directory
    }
    if(size < MIN_SIZE)
    {
        ThrowDamaged();
    }
    NDirectoryItem item;
    item.attributes = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // security
    item.childOffset = parser.ReadLe64();
    parser.Skip(4 * sizeof(quint64)); // unused fields, and the times of creation and access
    item.modified = parser.ReadLe64();
    item.hash = parser.ReadBytes(HASH_SIZE);
    parser.Skip(sizeof(quint32));
    if((item.attributes & ATTRIBUTE_REPARSE) != 0)
    {
        item.reparseTag = parser.ReadLe32();
        parser.Skip(sizeof(quint32));
    }
    else
    {
        item.linkGroup = parser.ReadLe64();
    }
    const quint16 streamCount = parser.ReadLe16();
    parser.Skip(sizeof(quint16)); // size of the short name
    const quint16 nameSize = parser.ReadLe16();
    item.name = NNameDecoder::DecodeUtf16(parser.ReadBytes(nameSize));

    const auto align = [start](quint64 pos)
    {
        return start + (pos - start + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    };
    quint64 position = align(start + size);
    for(quint16 index = 0; index < streamCount; index++)
    {
        // The main data can also be one of the named streams, the one without a name.
        parser.Seek(position);
        const quint64 streamSize = parser.ReadLe64();
        parser.Skip(sizeof(quint64));
        const QByteArray hash = parser.ReadBytes(HASH_SIZE);
        const quint16 streamNameSize = parser.ReadLe16();
        if(streamNameSize == 0 && hash.count('\0') != HASH_SIZE)
        {
            item.hash = hash;
        }
        if(streamSize == 0)
        {
            ThrowDamaged();
        }
        position = align(position + streamSize);
    }
    if(position < parser.GetPos())
    {
        ThrowDamaged();
    }
    parser.Seek(std::min(position, parser.GetPos() + parser.GetLeft()));
    return item;
}

QByteArray NWimParser::ReadSolid(const NWimResource& resource)
{
    const NWimSolid& solid = *this->solids[resource.solidIndex];
    QByteArray data;
    quint64 chunkStart = 0;
    for(size_t index = 0; index < solid.chunks.size() && static_cast<quint64>(data.size()) < resource.size; index++)
    {
        const quint64 chunkSize = solid.chunks[index].size;
        const quint64 position = resource.offset + static_cast<quint64>(data.size());
        if(position < chunkStart + chunkSize)
        {
            const std::pair chunkIndex(resource.solidIndex, index);
            if(this->solidChunk.empty() || this->solidChunkIndex != chunkIndex)
            {
                this->solidChunk = solid.ReadChunk(*this->file, index);
                this->solidChunkIndex = chunkIndex;
            }
            const quint64 start = position - chunkStart;
            const quint64 count = std::min(chunkSize - start, resource.size - static_cast<quint64>(data.size()));
            data.append(reinterpret_cast<const char*>(this->solidChunk.data() + start), static_cast<qsizetype>(count));
        }
        chunkStart += chunkSize;
    }
    return data;
}

QString NWimParser::ReadLinkTarget(const NWimResource& resource, quint32 tag)
{
    constexpr quint64 MAX_SIZE = 64 * 1024;
    if(resource.size > MAX_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray data;
    if((resource.flags & NWimResource::FLAG_SOLID) != 0)
    {
        data = ReadSolid(resource);
    }
    else
    {
        data.resize(static_cast<qsizetype>(resource.size));
        NWimSource(this->file, resource, this->packing).ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
    }
    NByteParser parser(data);
    const quint16 fullOffset = parser.ReadLe16();
    const quint16 fullSize = parser.ReadLe16();
    const quint16 shownOffset = parser.ReadLe16();
    const quint16 shownSize = parser.ReadLe16();
    const quint64 textStart = parser.GetPos() + (tag == TAG_SYMLINK ? sizeof(quint32) : 0);
    parser.Seek(textStart + (shownSize > 0 ? shownOffset : fullOffset));
    QString target = NNameDecoder::DecodeUtf16(parser.ReadBytes(shownSize > 0 ? shownSize : fullSize));
    target.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return target;
}

void NWimParser::AddItem(const NDirectoryItem& item, const QString& path)
{
    NArchiveEntry entry;
    entry.path = path;
    entry.modified = NTimeDecoder::FromFileTime(item.modified);
    const bool isLink = (item.attributes & ATTRIBUTE_REPARSE) != 0 && (item.reparseTag == TAG_SYMLINK || item.reparseTag == TAG_JUNCTION);
    entry.isDirectory = (item.attributes & ATTRIBUTE_DIRECTORY) != 0 && !isLink;
    const auto found = this->resources.constFind(item.hash);
    if(isLink && found != this->resources.constEnd())
    {
        entry.linkTarget = ReadLinkTarget(*found, item.reparseTag);
    }
    if(entry.isDirectory || !entry.linkTarget.isEmpty())
    {
        this->reader->AddEntry(std::move(entry));
        return;
    }
    if(found == this->resources.constEnd())
    {
        if(item.hash.count('\0') != HASH_SIZE)
        {
            ThrowDamaged();
        }
        this->reader->AddEntry(std::move(entry)); // empty
        return;
    }

    const NWimResource resource = *found;
    entry.size = static_cast<qint64>(resource.size);
    if((resource.flags & NWimResource::FLAG_SOLID) != 0)
    {
        this->solidFiles.push_back({ std::move(entry), resource, item.hash });
        return;
    }
    this->reader->AddFile(std::move(entry), resource.size, std::nullopt, [file = this->file, packing = this->packing, resource, hash = item.hash]
                          {
                              NSourcePtr source = NWimSource::OpenParallel(file, resource, packing);
                              source = std::make_unique<NChecksumSource>(std::move(source), resource.size, std::make_unique<NHashChecksum>(QCryptographicHash::Sha1, hash));
                              return source;
                          });
    if(item.linkGroup != 0)
    {
        const qsizetype index = this->reader->GetEntries().size() - 1;
        const auto first = this->linkGroups.constFind(item.linkGroup);
        if(first == this->linkGroups.constEnd())
        {
            this->linkGroups.insert(item.linkGroup, index);
        }
        else
        {
            this->reader->MakeHardLink(index, *first);
        }
    }
}

void NWimParser::ReadDirectory(const QByteArray& data, quint64 offset, const QString& path, int depth)
{
    if(depth > MAX_DEPTH || this->visited.contains(offset))
    {
        ThrowDamaged();
    }
    this->visited.insert(offset);
    NByteParser parser(data);
    parser.Seek(offset);
    while(const std::optional<NDirectoryItem> item = ReadItem(parser))
    {
        const QString childPath = path + item->name;
        AddItem(*item, childPath);
        if((item->attributes & ATTRIBUTE_DIRECTORY) != 0 && (item->attributes & ATTRIBUTE_REPARSE) == 0 && item->childOffset != 0)
        {
            ReadDirectory(data, item->childOffset, childPath + QLatin1Char('/'), depth + 1);
        }
    }
}

void NWimParser::ReadImage(const NWimResource& metadata, const QString& prefix)
{
    constexpr quint64 ALIGNMENT = 8;
    if(metadata.size > MAX_METADATA_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray data(static_cast<qsizetype>(metadata.size), Qt::Uninitialized);
    NWimSource(this->file, metadata, this->packing).ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
    this->visited.clear();
    this->linkGroups.clear();
    // The security data comes first. Its size can be zero, but the size field itself is always there.
    const quint64 securitySize = std::max<quint64>(NByteParser(data).ReadLe32(), ALIGNMENT);
    NByteParser parser(data);
    parser.Seek((securitySize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
    const std::optional<NDirectoryItem> root = ReadItem(parser);
    if(root && root->childOffset != 0)
    {
        ReadDirectory(data, root->childOffset, prefix, 0);
    }
}

void NWimParser::AddSolidFiles()
{
    std::ranges::stable_sort(this->solidFiles, {}, [](const NSolidFile& item)
                             {
                                 return std::pair(item.resource.solidIndex, item.resource.offset);
                             });
    const NSolidFile* first = nullptr; // the first file with the same data
    qsizetype firstIndex = 0;
    for(const NSolidFile& item : this->solidFiles)
    {
        const bool isSameGroup = first && first->resource.solidIndex == item.resource.solidIndex;
        const bool isSameData = isSameGroup && first->hash == item.hash;
        if(!isSameGroup)
        {
            this->reader->AddStream([file = this->file, solid = std::shared_ptr<const NWimSolid>(this->solids[item.resource.solidIndex])]
                                    {
                                        NSourcePtr source = NWimSolid::Open(file, solid);
                                        return source;
                                    });
        }
        else if(!isSameData && item.resource.offset < first->resource.offset + first->resource.size)
        {
            ThrowDamaged();
        }
        this->reader->AddFile(item.entry, NPackedFile{ item.resource.offset, item.resource.size, std::nullopt, {}, item.hash });
        const qsizetype index = this->reader->GetEntries().size() - 1;
        if(isSameData)
        {
            this->reader->MakeHardLink(index, firstIndex);
        }
        else
        {
            first = &item;
            firstIndex = index;
        }
    }
}

NArchiveReaderPtr NWimParser::Parse()
{
    ReadHeader(0);
    ReadResources(0);
    for(size_t part = 1; part < this->file->GetPartCount(); part++)
    {
        const quint64 start = this->file->GetPartStart(part);
        ReadHeader(start);
        ReadResources(start);
    }
    for(size_t index = 0; index < this->images.size(); index++)
    {
        // Each image gets its own folder if there are several.
        const QString prefix = this->images.size() > 1 ? QString::number(index + 1) + QLatin1Char('/') : QString();
        ReadImage(this->images[index], prefix);
    }
    AddSolidFiles();
    return std::move(this->reader);
}

}
