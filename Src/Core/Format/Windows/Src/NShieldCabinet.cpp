#include "NShieldCabinet.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 NEW_VERSION = 6; // has larger fields
constexpr quint32 WIDE_VERSION = 17;
constexpr quint16 IS_SPLIT = 1;
constexpr quint16 IS_MIXED = 2; // the bytes are changed, so that the files are harder to read
constexpr quint16 IS_PACKED = 4;
constexpr quint16 IS_UNUSED = 8;
constexpr quint64 HEAD_SIZE = 20;
constexpr quint64 RECORD_SIZE = 0x57;
constexpr int GROUPS = 71;

// Undoes how the bytes of a file are changed. This depends on their place.
NFileReaderPtr Unmix(const NFileReaderPtr& file)
{
    const auto read = [file](const quint64 offset, quint8* const out, const size_t size)
    {
        constexpr quint8 MASK = 0xD5;
        constexpr quint64 PERIOD = 0x47;
        const size_t count = file->ReadAt(offset, out, size);
        for(size_t index = 0; index < count; index++)
        {
            out[index] = static_cast<quint8>(std::rotr(static_cast<quint8>(out[index] ^ MASK), 2) - (offset + index) % PERIOD);
        }
        return count;
    };
    NFileReaderPtr plain = std::make_shared<NFileReader>(file, file->GetSize(), read);
    return plain;
}

NFileReaderPtr Append(const NFileReaderPtr& file, const QByteArray& bytes)
{
    const auto read = [file, bytes](const quint64 offset, quint8* const out, const size_t size)
    {
        size_t count = offset < file->GetSize() ? file->ReadAt(offset, out, size) : 0;
        if(offset + count >= file->GetSize())
        {
            const QByteArray rest = bytes.mid(static_cast<qsizetype>(offset + count - file->GetSize()), static_cast<qsizetype>(size - count));
            std::ranges::copy(rest, out + count);
            count += static_cast<size_t>(rest.size());
        }
        return count;
    };
    NFileReaderPtr whole = std::make_shared<NFileReader>(file, file->GetSize() + static_cast<quint64>(bytes.size()), read);
    return whole;
}

// Blocks that are packed on their own, each with its size in front of it. The oldest versions wrote one long stream instead.
class NShieldSource final : public NByteSource
{
public:
    explicit NShieldSource(NFileReaderPtr file)
        : file(std::move(file))
    {
        if(!HasBlocks())
        {
            const NFileReaderPtr whole = Append(this->file, QByteArray::fromHex("010000ffff")); // A long stream has no last block.
            this->block = std::make_unique<NInflateDecoder>(MakeInput(std::make_unique<NFileSource>(whole, 0, whole->GetSize())));
            this->pos = this->file->GetSize();
        }
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = this->block ? this->block->Read(out, size) : 0;
        while(count == 0 && size > 0 && this->pos < this->file->GetSize())
        {
            constexpr qsizetype EXTRA = 4; // The last byte can be missing.
            const quint16 packedSize = ReadSize(this->pos);
            const QByteArray packed = this->file->ReadBlock(this->pos + sizeof(packedSize), packedSize) + QByteArray(EXTRA, '\0');
            this->pos += sizeof(packedSize) + packedSize;
            this->block = std::make_unique<NInflateDecoder>(MakeInput(std::make_unique<NMemorySource>(packed)));
            count = this->block->Read(out, size);
        }
        return count;
    }

private:
    [[nodiscard]] quint16 ReadSize(quint64 offset) const
    {
        const QByteArray bytes = this->file->ReadBlock(offset, sizeof(quint16));
        return qFromLittleEndian<quint16>(bytes.constData());
    }

    // True if the sizes lead to the end of the file.
    [[nodiscard]] bool HasBlocks() const
    {
        quint64 place = 0;
        while(this->file->GetSize() - place > sizeof(quint16))
        {
            const quint16 size = ReadSize(place);
            if(size == 0 || size > this->file->GetSize() - place - sizeof(size))
            {
                return false;
            }
            place += sizeof(size) + size;
        }
        return place == this->file->GetSize();
    }

    NFileReaderPtr file;
    quint64 pos = 0;
    NSourcePtr block;
};

// True if this is packed data, although it is as large as the plain file. Only small files can be like this.
bool CanUnpack(const NFileReaderPtr& file, const quint64 size)
{
    constexpr quint64 MAX_SIZE = 64 * 1024;
    bool canUnpack = false;
    if(size <= MAX_SIZE && file->GetSize() >= size)
    {
        try
        {
            NShieldSource source(std::make_shared<NFileReader>(file, std::vector<NExtent>{ { 0, size } }));
            const QByteArray plain = NGamePack::ReadAll(source, size);
            canUnpack = static_cast<quint64>(plain.size()) == size;
        }
        catch(const NArchiveError&)
        {
            canUnpack = false;
        }
    }
    return canUnpack;
}

}

NShieldCabinet::NShieldCabinet(const NOpenFile& open, NOpenFile openNext)
    : openNext(std::move(openNext))
{
    constexpr quint32 IS_OUTSIDE = 0x20;
    constexpr int MAX_VOLUMES = 999;
    constexpr quint64 VERSION_BITS = 24;
    constexpr quint64 TABLE_FIELDS = 12;
    constexpr quint64 MAX_COUNT = 10'000'000;
    for(int number = 1; number <= MAX_VOLUMES; number++)
    {
        const NFileReaderPtr volume = open(QStringLiteral("%1.cab").arg(number));
        if(!volume)
        {
            break;
        }
        this->volumes.push_back({ .file = volume });
    }
    this->header = open(QStringLiteral("1.hdr"));
    this->header = !this->header && !this->volumes.empty() ? this->volumes.front().file : this->header;
    if(!this->header)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("data1.hdr"));
    }
    NByteParser head(this->header->ReadBlock(0, HEAD_SIZE));
    head.Skip(static_cast<quint64>(MAGIC.size()));
    const quint32 number = head.ReadLe32();
    const quint32 kind = number >> VERSION_BITS;
    this->version = kind == 1 ? number >> 12 & 0xF : (number & 0xFFFF) / 100;
    this->isOutside = (head.ReadLe32() & IS_OUTSIDE) != 0 && this->version < NEW_VERSION;
    this->start = head.ReadLe32();
    if(head.ReadLe32() == 0)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("data1.hdr"));
    }
    for(NVolume& volume : this->volumes)
    {
        volume = ReadVolume(volume.file);
    }

    constexpr quint64 FIELDS_SIZE = 0x30;
    NByteParser fields(this->header->ReadBlock(this->start, FIELDS_SIZE));
    fields.Skip(TABLE_FIELDS);
    this->tableStart = this->start + fields.ReadLe32();
    fields.Skip(sizeof(quint32));
    const quint64 tableSize = fields.ReadLe32();
    fields.Skip(sizeof(quint32));
    this->folderCount = fields.ReadLe32();
    fields.Skip(sizeof(quint16));
    this->sourceCount = fields.ReadLe16();
    fields.Skip(sizeof(quint32));
    this->fileCount = fields.ReadLe32();
    const quint32 second = fields.ReadLe32();
    this->filesStart = this->tableStart + second;
    // Discs can have a folder for each group of files. The table has their names between the others.
    if(this->version >= NEW_VERSION || second != sizeof(quint32) * (quint64{ this->folderCount } + this->sourceCount))
    {
        this->sourceCount = 0;
    }
    NGamePack::CheckCount(quint64{ this->folderCount } + this->fileCount, sizeof(quint32), std::min(tableSize + this->header->GetSize(), MAX_COUNT * sizeof(quint32)));
    const quint64 placeCount = quint64{ this->folderCount } + this->sourceCount + (this->version >= NEW_VERSION ? 0 : this->fileCount);
    NByteParser table(this->header->ReadBlock(this->tableStart, placeCount * sizeof(quint32)));
    for(quint64 index = 0; index < placeCount; index++)
    {
        this->places.push_back(table.ReadLe32());
    }
    ReadGroups();
}

NShieldCabinet::NVolume NShieldCabinet::ReadVolume(const NFileReaderPtr& file) const
{
    constexpr quint64 SIZE = 64;
    constexpr quint32 UNKNOWN = 0x7FFFFFFF;
    const bool isNew = this->version >= NEW_VERSION;
    NByteParser parser(file->ReadBlock(HEAD_SIZE, std::min(SIZE, file->GetSize() - std::min(file->GetSize(), HEAD_SIZE))));
    parser.Skip(sizeof(quint64)); // where the data starts
    const auto read = [&parser, isNew]
    {
        const quint64 value = isNew ? parser.ReadLe64() : parser.ReadLe32();
        return value;
    };
    NVolume volume;
    volume.file = file;
    volume.firstFile = parser.ReadLe32();
    volume.lastFile = parser.ReadLe32();
    volume.firstPart.offset = read();
    static_cast<void>(read()); // the plain size
    volume.firstPart.size = read();
    volume.lastPart.offset = read();
    static_cast<void>(read());
    volume.lastPart.size = read();
    volume.lastPart = volume.lastPart.offset == UNKNOWN ? NExtent{} : volume.lastPart;
    return volume;
}

QString NShieldCabinet::ReadHeaderText(const quint64 offset) const
{
    constexpr size_t MAX_TEXT = 1024;
    QByteArray bytes = this->header->Peek(offset, MAX_TEXT);
    if(this->version >= WIDE_VERSION)
    {
        QString text;
        for(qsizetype pos = 0; pos + 1 < bytes.size(); pos += sizeof(char16_t))
        {
            const QChar letter(qFromLittleEndian<quint16>(bytes.constData() + pos));
            if(letter.isNull())
            {
                break;
            }
            text += letter;
        }
        return text;
    }
    const qsizetype end = bytes.indexOf('\0');
    bytes.truncate(end < 0 ? bytes.size() : end);
    const QString text = NNameDecoder::Decode(bytes);
    return text;
}

QString NShieldCabinet::ReadText(const quint64 offset) const
{
    const QString text = ReadHeaderText(this->tableStart + offset);
    return text;
}

void NShieldCabinet::ReadGroups()
{
    constexpr quint64 LISTS_PLACE = 0x3E;
    constexpr quint64 FILES_PLACE = 0x4C;
    constexpr quint64 FOLDER_PLACE = 0x58;
    constexpr quint64 NEW_FILES_PLACE = 0x16;
    constexpr int MAX_GROUPS = 10'000;
    NByteParser lists(this->header->ReadBlock(this->start + LISTS_PLACE, GROUPS * sizeof(quint32)));
    int count = 0; // A damaged list can be a circle.
    for(int index = 0; index < GROUPS; index++)
    {
        quint32 place = lists.ReadLe32();
        while(place != 0 && count < MAX_GROUPS)
        {
            count++;
            NByteParser item(this->header->ReadBlock(this->start + place, sizeof(quint32) * 3));
            NGroup group;
            group.name = ReadHeaderText(this->start + item.ReadLe32());
            const quint64 record = this->start + item.ReadLe32();
            place = item.ReadLe32();
            NByteParser files(this->header->ReadBlock(record + (this->version >= NEW_VERSION ? NEW_FILES_PLACE : FILES_PLACE), sizeof(quint32) * 2));
            group.firstFile = files.ReadLe32();
            group.lastFile = files.ReadLe32();
            if(this->version < NEW_VERSION)
            {
                const QByteArray folder = this->header->Peek(record + FOLDER_PLACE, sizeof(quint32));
                const quint32 offset = folder.size() == sizeof(quint32) ? qFromLittleEndian<quint32>(folder.constData()) : 0;
                group.folder = offset != 0 ? ReadHeaderText(this->start + offset) : QString();
            }
            if(group.firstFile <= group.lastFile && group.firstFile < this->fileCount)
            {
                this->groups.push_back(std::move(group));
            }
        }
    }
}

NShieldCabinet::NFile NShieldCabinet::ReadFile(const quint32 index) const
{
    constexpr qsizetype HASH_SIZE = 16;
    constexpr quint64 OLD_SIZE = 42;
    constexpr quint64 DATE_GAP = 4;
    constexpr quint32 HASH_VERSION = 5;
    constexpr quint8 HAS_PREVIOUS = 1;
    NFile file;
    if(this->version >= NEW_VERSION)
    {
        NByteParser parser(this->header->ReadBlock(this->filesStart + index * RECORD_SIZE, RECORD_SIZE));
        file.flags = parser.ReadLe16();
        file.size = parser.ReadLe64();
        file.packedSize = parser.ReadLe64();
        file.offset = parser.ReadLe64();
        file.hash = parser.ReadBytes(HASH_SIZE);
        parser.Skip(HASH_SIZE);
        file.name = parser.ReadLe32();
        file.folder = parser.ReadLe16();
        parser.Skip(DATE_GAP);
        file.time = quint32{ parser.ReadLe16() } << 16;
        file.time |= parser.ReadLe16();
        parser.Skip(DATE_GAP);
        file.linkTarget = parser.ReadLe32();
        parser.Skip(sizeof(quint32)); // the next one
        file.isLink = (parser.ReadU8() & HAS_PREVIOUS) != 0;
        file.volume = parser.ReadLe16();
        return file;
    }
    const quint64 place = this->tableStart + this->places[this->folderCount + this->sourceCount + size_t{ index }];
    NByteParser parser(this->header->ReadBlock(place, OLD_SIZE + (this->version == HASH_VERSION ? HASH_SIZE : 0)));
    file.name = parser.ReadLe32();
    file.folder = parser.ReadLe16();
    file.source = parser.ReadLe16();
    file.flags = parser.ReadLe16() & static_cast<quint16>(~IS_MIXED);
    file.size = parser.ReadLe32();
    file.packedSize = parser.ReadLe32();
    parser.Skip(sizeof(quint32));
    file.time = parser.ReadLe32() << 16;
    file.time |= parser.ReadLe32() & 0xFFFF;
    parser.Skip(sizeof(quint64));
    file.offset = parser.ReadLe32();
    file.hash = this->version == HASH_VERSION ? parser.ReadBytes(HASH_SIZE) : QByteArray();
    return file;
}

NFileReaderPtr NShieldCabinet::FindData(const quint32 index, const NFile& file) const
{
    const auto throwMissing = [](const size_t number)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("data%1.cab").arg(number));
    };
    size_t number = std::max<size_t>(file.volume, 1);
    while(this->version < NEW_VERSION && number <= this->volumes.size() && index > this->volumes[number - 1].lastFile)
    {
        number++; // Old versions do not say which volume it is.
    }
    if(number > this->volumes.size())
    {
        throwMissing(number);
    }
    const quint64 wanted = (file.flags & IS_PACKED) != 0 ? file.packedSize : file.size;
    const auto isPart = [&](const quint32 end, const NExtent& part)
    {
        return index == end && part.size != 0 && ((file.flags & IS_SPLIT) != 0 || (this->version < NEW_VERSION && part.size < wanted));
    };
    const NVolume& first = this->volumes[number - 1];
    std::vector<std::pair<NFileReaderPtr, NExtent>> pieces;
    const bool isAtEnd = isPart(first.lastFile, first.lastPart);
    const bool isAtStart = !isAtEnd && isPart(first.firstFile, first.firstPart);
    pieces.emplace_back(first.file, isAtEnd ? first.lastPart : (isAtStart ? first.firstPart : NExtent{ file.offset, wanted }));
    quint64 size = pieces.back().second.size;
    while(size < wanted)
    {
        number++;
        if(number > this->volumes.size())
        {
            throwMissing(number);
        }
        const NVolume& next = this->volumes[number - 1];
        const bool isWhole = index == next.lastFile && index != next.firstFile;
        const NExtent& part = isWhole ? next.lastPart : next.firstPart;
        if(part.size == 0 || (index != next.firstFile && index != next.lastFile))
        {
            ThrowDamaged();
        }
        pieces.emplace_back(next.file, part);
        size += part.size;
    }

    std::vector<NFileReaderPtr> parts;
    std::vector<quint64> starts;
    quint64 end = 0;
    for(const auto& [volume, extent] : pieces)
    {
        if(extent.offset > volume->GetSize() || extent.size > volume->GetSize() - extent.offset)
        {
            ThrowDamaged();
        }
        parts.push_back(std::make_shared<NFileReader>(volume, std::vector<NExtent>{ extent }));
        starts.push_back(end);
        end += extent.size;
    }
    NFileReaderPtr data = parts.front();
    if(parts.size() > 1)
    {
        const auto read = [parts, starts, end](const quint64 offset, quint8* const out, const size_t size)
        {
            if(offset >= end)
            {
                return size_t{ 0 };
            }
            const size_t part = static_cast<size_t>(std::ranges::upper_bound(starts, offset) - starts.begin()) - 1;
            const size_t count = parts[part]->ReadAt(offset - starts[part], out, size);
            return count;
        };
        data = std::make_shared<NFileReader>(this->header, std::min(end, wanted), read);
    }
    data = (file.flags & IS_MIXED) != 0 ? Unmix(data) : data;
    return data;
}

NFileReaderPtr NShieldCabinet::FindNext(const quint32 index, const NFile& file) const
{
    const QString name = ReadText(file.name);
    const QString path = (file.folder < this->folderCount ? ReadText(this->places[file.folder]) + QLatin1Char('/') : QString()) + name;
    QStringList paths;
    if(file.source < this->sourceCount)
    {
        paths.append(ReadText(this->places[size_t{ this->folderCount } + file.source]) + QLatin1Char('/') + name);
    }
    for(const NGroup& group : this->groups)
    {
        if(index >= group.firstFile && index <= group.lastFile && !group.folder.isEmpty())
        {
            paths.append(group.folder + QLatin1Char('/') + path);
        }
    }
    paths.append(path);
    NFileReaderPtr found;
    for(qsizetype place = 0; place < paths.size() && !found && this->openNext; place++)
    {
        found = this->openNext(NGamePack::CleanPath(paths[place]));
    }
    if(!found)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, NGamePack::CleanPath(path));
    }
    return found;
}

NSourcePtr NShieldCabinet::OpenFile(const quint32 index, const NFile& file) const
{
    const bool isNext = this->isOutside && file.size > 0;
    NFileReaderPtr data = isNext ? FindNext(index, file) : FindData(index, file);
    bool isPacked = (file.flags & IS_PACKED) != 0;
    if(isNext)
    {
        // Other data can follow, and the last bytes of a packed file can be missing. Files that are not packed are often marked as packed.
        static constexpr std::array<char, 5> END{ 0x00, 0x00, 0x00, '\xFF', '\xFF' };
        isPacked = isPacked && (file.packedSize != file.size || CanUnpack(data, file.size));
        const quint64 wanted = isPacked ? file.packedSize : file.size;
        const quint64 missing = wanted - std::min(wanted, data->GetSize());
        if(missing > (isPacked ? END.size() : 0))
        {
            ThrowDamaged();
        }
        data = std::make_shared<NFileReader>(data, std::vector<NExtent>{ { 0, wanted - missing } });
        data = missing > 0 ? Append(data, QByteArray(END.data(), END.size()).last(static_cast<qsizetype>(missing))) : data;
    }
    NSourcePtr plain;
    if(isPacked)
    {
        plain = std::make_unique<NShieldSource>(data);
    }
    else
    {
        plain = std::make_unique<NFileSource>(data, 0, data->GetSize());
    }
    return plain;
}

void NShieldCabinet::AddFiles(NPackedReader& reader, const QString& prefix) const
{
    constexpr int MAX_LINKS = 1000;
    NUniquePaths paths;
    const auto self = std::make_shared<NShieldCabinet>(*this); // The reader lives longer than this object.
    for(quint32 index = 0; index < this->fileCount; index++)
    {
        const NFile file = ReadFile(index);
        if((file.flags & IS_UNUSED) != 0 || file.name == 0 || file.offset == 0)
        {
            continue;
        }
        const auto group = std::ranges::find_if(this->groups, [index](const NGroup& item)
                                                {
                                                    return index >= item.firstFile && index <= item.lastFile;
                                                });
        QString path = prefix;
        if(group != this->groups.end() && this->groups.size() > 1)
        {
            path += group->name + QLatin1Char('/');
        }
        if(file.folder < this->folderCount)
        {
            path += ReadText(this->places[file.folder]) + QLatin1Char('/');
        }
        path += ReadText(file.name);

        // Files with the same data are stored once.
        quint32 source = index;
        NFile stored = file;
        for(int count = 0; stored.isLink && stored.linkTarget < this->fileCount && count < MAX_LINKS; count++)
        {
            source = stored.linkTarget;
            stored = ReadFile(source);
        }
        NArchiveEntry entry;
        entry.path = paths.Make(NGamePack::CleanPath(path));
        entry.size = static_cast<qint64>(std::min<quint64>(file.size, std::numeric_limits<qint64>::max()));
        entry.modified = NTimeDecoder::FromDos(file.time);
        const auto open = [self, source, stored]
        {
            NSourcePtr data = self->OpenFile(source, stored);
            return data;
        };
        reader.AddStream(open);
        NPackedFile packed;
        packed.size = file.size;
        packed.hash = file.hash.count('\0') == file.hash.size() ? QByteArray() : file.hash;
        reader.AddFile(std::move(entry), std::move(packed));
    }
}

}
