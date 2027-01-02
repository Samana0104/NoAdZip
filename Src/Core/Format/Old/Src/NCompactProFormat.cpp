#include "NCompactProFormat.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NChecksum.h"
#include "NChecksumSource.h"
#include "NCompactDecoder.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NMacFile.h"
#include "NMacRunDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 8;
constexpr quint16 IS_LOCKED = 1;
constexpr quint16 IS_RESOURCE_PACKED = 2;
constexpr quint16 IS_DATA_PACKED = 4;

struct NPart
{
    quint64 offset = 0;
    quint32 size = 0;
    quint32 packedSize = 0;
    bool isPacked = false; // Otherwise it has only run lengths.
};

NSourcePtr OpenPart(const NFileReaderPtr& file, const NPart& part)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, part.offset, part.packedSize);
    if(part.isPacked)
    {
        source = std::make_unique<NCompactDecoder>(MakeInput(std::move(source)), part.packedSize);
    }
    source = std::make_unique<NMacRunDecoder>(MakeInput(std::move(source)));
    return source;
}

// The checksum is about the resources and then the data. It has the bits of CRC-32, but they are not flipped at the end.
class NMacChecksum final : public NChecksum
{
public:
    NMacChecksum(const quint32 start, const quint32 expected)
        : crc(start)
        , expected(expected)
    {
    }

    void Update(const quint8* data, const size_t size) override
    {
        this->crc = NCrc32::Update(this->crc, data, size);
    }

    [[nodiscard]] bool IsMatch() const override
    {
        return ~this->crc == this->expected;
    }

private:
    quint32 crc;
    quint32 expected;
};

NSourcePtr OpenData(const NFileReaderPtr& file, const NPart& resource, const NPart& data, const quint32 expected)
{
    quint32 crc = 0;
    if(resource.size > 0)
    {
        constexpr size_t BUFFER_SIZE = 64 * 1024;
        std::vector<quint8> buffer(BUFFER_SIZE);
        const NSourcePtr source = OpenPart(file, resource);
        for(quint64 left = resource.size; left > 0;)
        {
            const size_t count = source->Read(buffer.data(), static_cast<size_t>(std::min<quint64>(buffer.size(), left)));
            if(count == 0)
            {
                ThrowDamaged();
            }
            crc = NCrc32::Update(crc, buffer.data(), count);
            left -= count;
        }
    }
    NSourcePtr source = std::make_unique<NChecksumSource>(OpenPart(file, data), data.size, std::make_unique<NMacChecksum>(crc, expected));
    return source;
}

struct NItem
{
    NMacFile mac; // For a folder, only the name is set.
    QString path;
    bool isFolder = false;
    bool isLocked = false;
    quint32 crc = 0;
    NPart data;
    NPart resource;
};

// Throws DAMAGED if this is no such list.
std::vector<NItem> ReadList(const NFileReader& file)
{
    constexpr quint64 MAX_LIST = 16 * 1024 * 1024;
    constexpr quint8 IS_FOLDER = 0x80;
    NByteParser header(file.ReadBlock(0, HEADER_SIZE));
    header.Skip(sizeof(quint32)); // mark, number of the volume, and a number that all volumes share
    const quint64 offset = header.ReadBe32();
    if(offset < HEADER_SIZE || offset > file.GetSize() || file.GetSize() - offset > MAX_LIST)
    {
        ThrowDamaged();
    }
    const QByteArray bytes = file.ReadBlock(offset, file.GetSize() - offset);
    NByteParser parser(bytes);
    const quint32 expected = parser.ReadBe32();
    const quint16 count = parser.ReadBe16();
    parser.Skip(parser.ReadU8()); // comment

    struct NFolder
    {
        QString path;
        qint32 left = 0; // entries in it, also those in other folders
    };
    std::vector<NFolder> folders;
    std::vector<NItem> items;
    for(quint16 index = 0; index < count; index++)
    {
        while(!folders.empty() && folders.back().left == 0)
        {
            folders.pop_back();
        }
        for(NFolder& folder : folders)
        {
            folder.left--;
        }
        NItem item;
        const quint8 kind = parser.ReadU8();
        item.isFolder = (kind & IS_FOLDER) != 0;
        item.mac.name = parser.ReadBytes(kind & ~IS_FOLDER);
        item.path = (folders.empty() ? QString() : folders.back().path) + (item.mac.name.isEmpty() ? QStringLiteral("file%1").arg(index + 1) : NMacFile::DecodeName(item.mac.name));
        if(item.isFolder)
        {
            constexpr size_t MAX_DEPTH = 256;
            folders.push_back({ item.path + QLatin1Char('/'), parser.ReadBe16() });
            if(folders.size() > MAX_DEPTH)
            {
                ThrowDamaged();
            }
            items.push_back(std::move(item));
            continue;
        }
        parser.Skip(1); // volume
        item.resource.offset = parser.ReadBe32();
        item.mac.kind = parser.ReadBytes(static_cast<quint64>(item.mac.kind.size()));
        item.mac.created = parser.ReadBe32();
        item.mac.modified = parser.ReadBe32();
        item.mac.flags = parser.ReadBe16();
        item.crc = parser.ReadBe32();
        const quint16 flags = parser.ReadBe16();
        item.isLocked = (flags & IS_LOCKED) != 0;
        item.resource.isPacked = (flags & IS_RESOURCE_PACKED) != 0;
        item.data.isPacked = (flags & IS_DATA_PACKED) != 0;
        item.resource.size = parser.ReadBe32();
        item.data.size = parser.ReadBe32();
        item.resource.packedSize = parser.ReadBe32();
        item.data.packedSize = parser.ReadBe32();
        item.data.offset = item.resource.offset + item.resource.packedSize;
        if(item.data.offset + item.data.packedSize > file.GetSize())
        {
            ThrowDamaged();
        }
        items.push_back(std::move(item));
    }
    const QByteArrayView list = QByteArrayView(bytes).sliced(sizeof(quint32), static_cast<qsizetype>(parser.GetPos() - sizeof(quint32)));
    const quint32 crc = ~NCrc32::Update(0, reinterpret_cast<const quint8*>(list.data()), static_cast<size_t>(list.size()));
    if(!IS_FUZZING && crc != expected)
    {
        ThrowDamaged();
    }
    return items;
}

}

QStringList NCompactProFormat::GetSuffixes() const
{
    return { QStringLiteral("cpt"), QStringLiteral("sea") };
}

bool NCompactProFormat::IsMatch(const NFileReader& file) const
{
    // The mark is only one byte, so the checksum of the list decides.
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    bool isMatch = head.size() == static_cast<qsizetype>(HEADER_SIZE) && head[0] == 1;
    if(isMatch)
    {
        try
        {
            isMatch = !ReadList(file).empty();
        }
        catch(const NArchiveError&)
        {
            isMatch = false;
        }
    }
    return isMatch;
}

NArchiveReaderPtr NCompactProFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    for(const NItem& item : ReadList(*file))
    {
        if(item.isFolder)
        {
            NArchiveEntry entry;
            entry.path = item.path;
            entry.isDirectory = true;
            reader->AddEntry(std::move(entry));
            continue;
        }
        const auto checkLock = [isLocked = item.isLocked]
        {
            if(isLocked)
            {
                ThrowUnsupported(QStringLiteral("Compact Pro: password"));
            }
        };
        const auto openData = [file, checkLock, resource = item.resource, data = item.data, crc = item.crc]
        {
            checkLock();
            NSourcePtr source = OpenData(file, resource, data, crc);
            return source;
        };
        const auto openResource = [file, checkLock, resource = item.resource]
        {
            checkLock();
            NSourcePtr source = OpenPart(file, resource);
            return source;
        };
        item.mac.AddTo(*reader, item.path, item.data.size, openData, item.resource.size, openResource, item.isLocked);
    }
    return reader;
}

}
