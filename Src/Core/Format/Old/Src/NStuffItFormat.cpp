#include "NStuffItFormat.h"

#include <QSet>

#include "NArchiveError.h"
#include "NArsenicDecoder.h"
#include "NByteHuffmanDecoder.h"
#include "NByteParser.h"
#include "NChecksum.h"
#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NLzhufDecoder.h"
#include "NLzwDecoder.h"
#include "NMacFile.h"
#include "NRunDecoder.h"
#include "NStuffItDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView NEW_MAGIC{ "StuffIt (c)1997-" };
constexpr QByteArrayView OLD_MARK{ "rLau" }; // at the place of the next constant
constexpr quint64 OLD_MARK_POS = 10;
constexpr quint64 OLD_HEADER_SIZE = 22;
constexpr quint8 IS_LOCKED = 0x10; // in the method of old archives

enum class NStuffItMethod : quint8
{
    STORE = 0,
    RUNS = 1,
    LZW = 2,
    HUFFMAN = 3,
    LZAH = 5,
    LZ_HUFFMAN = 13,
    SORTED = 15
};

// One of the two parts of a file
struct NPart
{
    quint64 offset = 0;
    quint32 size = 0;
    quint32 packedSize = 0;
    quint16 crc = 0;
    quint8 method = 0;
};

NSourcePtr OpenPart(const NFileReaderPtr& file, const NPart& part)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, part.offset, part.packedSize);
    bool hasCrc = true;
    switch(static_cast<NStuffItMethod>(part.method))
    {
    case NStuffItMethod::STORE:
        break;
    case NStuffItMethod::RUNS:
        source = std::make_unique<NRunDecoder>(MakeInput(std::move(source)));
        break;
    case NStuffItMethod::LZW:
    {
        constexpr unsigned MAX_CODE_BITS = 14;
        source = std::make_unique<NLzwDecoder>(MakeInput(std::move(source)), NLzwStyle{ MAX_CODE_BITS, true, false, true });
        break;
    }
    case NStuffItMethod::HUFFMAN:
        source = std::make_unique<NByteHuffmanDecoder>(MakeInput(std::move(source)), part.size);
        break;
    case NStuffItMethod::LZAH:
        source = std::make_unique<NLzhufDecoder>(MakeInput(std::move(source)), part.size);
        break;
    case NStuffItMethod::LZ_HUFFMAN:
        source = std::make_unique<NStuffItDecoder>(std::move(source), part.size);
        break;
    case NStuffItMethod::SORTED:
        source = std::make_unique<NArsenicDecoder>(MakeInput(std::move(source))); // It has its own checksum.
        hasCrc = false;
        break;
    default:
        ThrowUnsupported((part.method & IS_LOCKED) != 0 ? QStringLiteral("StuffIt: password") : QStringLiteral("StuffIt %1").arg(part.method));
    }
    if(hasCrc)
    {
        source = std::make_unique<NChecksumSource>(std::move(source), part.size, std::make_unique<NCrc16Checksum>(part.crc));
    }
    return source;
}

class NStuffItParser final
{
public:
    explicit NStuffItParser(const NFileReaderPtr& file)
        : file(file)
    {
    }

    NArchiveReaderPtr Parse()
    {
        try
        {
            if(this->file->Peek(0, static_cast<size_t>(NEW_MAGIC.size())) == NEW_MAGIC)
            {
                ReadNew();
            }
            else
            {
                ReadOld();
            }
        }
        catch(const NArchiveError& error)
        {
            if(this->reader->GetEntries().isEmpty() || error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
            this->reader->SetListError(error);
        }
        return std::move(this->reader);
    }

private:
    static constexpr int MAX_DEPTH = 256;

    void AddFolder(const QString& path, const quint32 modified)
    {
        NArchiveEntry entry;
        entry.path = path;
        entry.isDirectory = true;
        entry.modified = NMacFile::DecodeTime(modified);
        this->reader->AddEntry(std::move(entry));
    }

    void AddFile(const NMacFile& mac, const QString& path, const NPart& data, const NPart& resource)
    {
        const auto open = [this](const NPart& part)
        {
            return [file = this->file, part]
            {
                NSourcePtr source = OpenPart(file, part);
                return source;
            };
        };
        mac.AddTo(*this->reader, path, data.size, open(data), resource.size, open(resource), ((data.method | resource.method) & IS_LOCKED) != 0);
    }

    // Versions 1 to 4: a header of the same size for each file. Two special ones start and end a folder.
    void ReadOld()
    {
        constexpr quint64 ENTRY_SIZE = 112;
        constexpr quint64 NAME_FIELD = 63;
        constexpr quint8 FOLDER_START = 32;
        constexpr quint8 FOLDER_END = 33;
        constexpr quint8 FOLDER_MASK = 0x6F; // without the bit for a password
        QStringList folders;
        for(quint64 offset = OLD_HEADER_SIZE; offset + ENTRY_SIZE <= this->file->GetSize();)
        {
            const QByteArray bytes = this->file->ReadBlock(offset, ENTRY_SIZE);
            NByteParser parser(bytes);
            NPart data;
            NPart resource;
            NMacFile mac;
            resource.method = parser.ReadU8();
            data.method = parser.ReadU8();
            const quint8 nameSize = parser.ReadU8();
            mac.name = parser.ReadBytes(NAME_FIELD).left(nameSize);
            mac.kind = parser.ReadBytes(static_cast<quint64>(mac.kind.size()));
            mac.flags = parser.ReadBe16();
            mac.created = parser.ReadBe32();
            mac.modified = parser.ReadBe32();
            resource.size = parser.ReadBe32();
            data.size = parser.ReadBe32();
            resource.packedSize = parser.ReadBe32();
            data.packedSize = parser.ReadBe32();
            resource.crc = parser.ReadBe16();
            data.crc = parser.ReadBe16();
            offset += ENTRY_SIZE;
            const QString name = mac.name.isEmpty() ? QStringLiteral("file%1").arg(this->reader->GetEntries().size() + 1) : NMacFile::DecodeName(mac.name);
            const QString path = (folders + QStringList{ name }).join(QLatin1Char('/'));
            const quint8 kind = resource.method & FOLDER_MASK;
            if(kind == FOLDER_START || (data.method & FOLDER_MASK) == FOLDER_START)
            {
                AddFolder(path, mac.modified);
                folders.push_back(name);
                if(folders.size() > MAX_DEPTH)
                {
                    ThrowDamaged();
                }
                continue;
            }
            if(kind == FOLDER_END || (data.method & FOLDER_MASK) == FOLDER_END)
            {
                if(!folders.isEmpty())
                {
                    folders.removeLast();
                }
                continue;
            }
            resource.offset = offset;
            data.offset = offset + resource.packedSize;
            offset = data.offset + data.packedSize;
            if(offset > this->file->GetSize())
            {
                ThrowDamaged();
            }
            AddFile(mac, path, data, resource);
        }
    }

    // Version 5: entries are linked, and folders point to the first one in them.
    void ReadNew()
    {
        constexpr quint64 FIRST_POS = 88;
        struct NPlace
        {
            quint64 offset = 0;
            QString folder;
            int depth = 0;
        };
        NByteParser header(this->file->ReadBlock(FIRST_POS, sizeof(quint32)));
        std::vector<NPlace> places{ { header.ReadBe32(), QString(), 0 } };
        QSet<quint64> known;
        while(!places.empty())
        {
            const NPlace place = places.back();
            places.pop_back();
            if(place.offset == 0)
            {
                continue;
            }
            if(known.contains(place.offset) || place.depth > MAX_DEPTH)
            {
                ThrowDamaged();
            }
            known.insert(place.offset);
            const NLinks links = ReadNewEntry(place.offset, place.folder);
            places.push_back({ links.next, place.folder, place.depth });
            if(links.child != 0)
            {
                places.push_back({ links.child, links.path + QLatin1Char('/'), place.depth + 1 });
            }
        }
    }

    struct NLinks
    {
        quint64 next = 0;
        quint64 child = 0;
        QString path;
    };

    NLinks ReadNewEntry(const quint64 start, const QString& folder)
    {
        constexpr quint32 MAGIC = 0xA5A5A5A5;
        constexpr quint64 HEADER_SIZE = 48;
        constexpr quint8 IS_ENCRYPTED = 0x20;
        constexpr quint8 IS_FOLDER = 0x40;
        constexpr quint32 NO_CHILD = 0xFFFFFFFF; // an entry that only marks the end of a folder
        constexpr quint16 HAS_RESOURCE = 1;
        NByteParser parser(this->file->ReadBlock(start, HEADER_SIZE));
        if(parser.ReadBe32() != MAGIC)
        {
            ThrowDamaged();
        }
        NMacFile mac;
        NPart data;
        NPart resource;
        NLinks links;
        const quint8 version = parser.ReadU8();
        parser.Skip(1);
        const quint16 headerSize = parser.ReadBe16();
        parser.Skip(1);
        const quint8 flags = parser.ReadU8();
        mac.created = parser.ReadBe32();
        mac.modified = parser.ReadBe32();
        parser.Skip(sizeof(quint32));
        links.next = parser.ReadBe32();
        parser.Skip(sizeof(quint32));
        const quint16 nameSize = parser.ReadBe16();
        parser.Skip(sizeof(quint16));
        data.size = parser.ReadBe32();
        data.packedSize = parser.ReadBe32();
        data.crc = parser.ReadBe16();
        parser.Skip(sizeof(quint16));
        data.method = parser.ReadU8();
        const quint8 secretSize = parser.ReadU8();
        const bool isFolder = (flags & IS_FOLDER) != 0;
        if(isFolder && data.size == NO_CHILD)
        {
            return links;
        }
        mac.name = this->file->ReadBlock(start + HEADER_SIZE + (isFolder ? 0 : secretSize), nameSize);
        links.path = folder + (mac.name.isEmpty() ? QStringLiteral("file%1").arg(this->reader->GetEntries().size() + 1) : NMacFile::DecodeName(mac.name));
        if(isFolder)
        {
            links.child = data.size;
            AddFolder(links.path, mac.modified);
            return links;
        }

        constexpr quint64 SECOND_SIZE = 50;
        const quint64 secondStart = start + headerSize;
        const QByteArray secondBytes = this->file->Peek(secondStart, SECOND_SIZE);
        NByteParser second(secondBytes);
        const bool hasResource = (second.ReadBe16() & HAS_RESOURCE) != 0;
        second.Skip(sizeof(quint16));
        mac.kind = second.ReadBytes(static_cast<quint64>(mac.kind.size()));
        mac.flags = second.ReadBe16();
        constexpr quint64 KIND_END = 14;
        second.Skip((version == 1 ? 36 : 32) - KIND_END);
        if(hasResource)
        {
            resource.size = second.ReadBe32();
            resource.packedSize = second.ReadBe32();
            resource.crc = second.ReadBe16();
            second.Skip(sizeof(quint16));
            resource.method = second.ReadU8();
            resource.offset = second.ReadU8(); // size of the information about the password
        }
        resource.offset += secondStart + second.GetPos();
        data.offset = resource.offset + resource.packedSize;
        if(data.offset + data.packedSize > this->file->GetSize())
        {
            ThrowDamaged();
        }
        if((flags & IS_ENCRYPTED) != 0)
        {
            data.method |= IS_LOCKED;
            resource.method |= IS_LOCKED;
        }
        AddFile(mac, links.path, data, resource);
        return links;
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NStuffItFormat::GetSuffixes() const
{
    return { QStringLiteral("sit"), QStringLiteral("sea") };
}

bool NStuffItFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, OLD_HEADER_SIZE);
    const bool isOld = head.size() == static_cast<qsizetype>(OLD_HEADER_SIZE) && (head.startsWith("SIT!") || (head.startsWith("ST") && QByteArrayView(head).sliced(OLD_MARK_POS).startsWith(OLD_MARK)));
    return isOld || head.startsWith(NEW_MAGIC);
}

NArchiveReaderPtr NStuffItFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NStuffItParser(file).Parse();
    return reader;
}

}
