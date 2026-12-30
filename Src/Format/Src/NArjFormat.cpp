#include "NArjFormat.h"

#include <QRegularExpression>

#include "NArjFastDecoder.h"
#include "NByteParser.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NJoinedSource.h"
#include "NLzhDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NProgramFile.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PREFIX_SIZE = 4; // magic and size
constexpr quint16 MAX_HEADER_SIZE = 2600;
constexpr quint16 MIN_HEADER_SIZE = 30;

constexpr size_t WINDOW_SIZE = 26624;
constexpr size_t OFFSET_SYMBOLS = 17;
constexpr unsigned OFFSET_COUNT_BITS = 5;

constexpr quint8 FLAG_ENCRYPTED = 0x01;
constexpr quint8 FLAG_VOLUME = 0x04;    // the file goes on in the next volume
constexpr quint8 FLAG_CONTINUED = 0x08; // the file started in the volume before

enum class NArjMethod : quint8
{
    STORE = 0,
    BEST = 1,
    NORMAL = 2,
    FAST = 3,
    FASTEST = 4
};

enum class NArjType : quint8
{
    BINARY = 0,
    TEXT = 1,
    MAIN = 2,
    DIRECTORY = 3
};

struct NArjHeader
{
    quint8 host = 0;
    quint8 flags = 0;
    quint8 method = 0;
    NArjType type = NArjType::BINARY;
    quint8 passwordModifier = 0;
    quint32 time = 0;
    quint32 packedSize = 0;
    quint32 size = 0;
    quint32 crc = 0;
    quint16 mode = 0;
    QByteArray name;
    quint64 dataOffset = 0;
};

struct NArjItem
{
    NArjHeader header;
    std::vector<NArjHeader> parts; // one in each volume
};

QByteArray GetMagic()
{
    return QByteArrayLiteral("\x60\xEA");
}

bool IsMainHeader(const NFileReader& file, quint64 offset)
{
    constexpr qsizetype TYPE_POS = 6;
    const QByteArray prefix = file.Peek(offset, PREFIX_SIZE);
    if(prefix.size() < static_cast<qsizetype>(PREFIX_SIZE) || !prefix.startsWith(GetMagic()))
    {
        return false;
    }
    const quint16 size = qFromLittleEndian<quint16>(prefix.constData() + sizeof(quint16));
    if(size < MIN_HEADER_SIZE || size > MAX_HEADER_SIZE)
    {
        return false;
    }
    const QByteArray data = file.Peek(offset + PREFIX_SIZE, size + sizeof(quint32));
    const bool isValid = data.size() == static_cast<qsizetype>(size + sizeof(quint32)) && static_cast<quint8>(data.at(TYPE_POS)) == static_cast<quint8>(NArjType::MAIN) && NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), size) == qFromLittleEndian<quint32>(data.constData() + size);
    return isValid;
}

// Returns nullopt at the end of the archive.
std::optional<NArjHeader> ReadHeader(const NFileReader& file, quint64 offset)
{
    NByteParser prefix(file.ReadBlock(offset, PREFIX_SIZE));
    if(prefix.ReadBytes(sizeof(quint16)) != GetMagic())
    {
        ThrowDamaged();
    }
    const quint16 size = prefix.ReadLe16();
    if(size == 0)
    {
        return std::nullopt;
    }
    if(size < MIN_HEADER_SIZE || size > MAX_HEADER_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray data = file.ReadBlock(offset + PREFIX_SIZE, size + sizeof(quint32));
    if(NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), size) != qFromLittleEndian<quint32>(data.constData() + size))
    {
        ThrowDamaged();
    }

    NArjHeader header;
    NByteParser parser(data.first(size));
    const quint8 firstSize = parser.ReadU8();
    parser.Skip(2); // versions
    header.host = parser.ReadU8();
    header.flags = parser.ReadU8();
    header.method = parser.ReadU8();
    header.type = static_cast<NArjType>(parser.ReadU8());
    header.passwordModifier = parser.ReadU8();
    header.time = parser.ReadLe32();
    header.packedSize = parser.ReadLe32();
    header.size = parser.ReadLe32();
    header.crc = parser.ReadLe32();
    parser.Skip(sizeof(quint16));
    header.mode = parser.ReadLe16();
    parser.Seek(firstSize);
    header.name = parser.ReadCString();

    // Extended headers, which nobody uses
    quint64 position = offset + PREFIX_SIZE + size + sizeof(quint32);
    quint16 extensionSize = 0;
    do
    {
        extensionSize = NByteParser(file.ReadBlock(position, sizeof(quint16))).ReadLe16();
        position += sizeof(quint16);
        if(extensionSize != 0)
        {
            position += extensionSize + sizeof(quint32);
        }
    } while(extensionSize != 0);
    header.dataOffset = position;
    return header;
}

// The encryption of ARJ: the password over and over
class NArjCipherSource final : public NByteSource
{
public:
    NArjCipherSource(NSourcePtr source, QByteArray password, quint8 modifier)
        : source(std::move(source))
        , password(std::move(password))
        , modifier(modifier)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        for(size_t index = 0; index < count; index++)
        {
            out[index] ^= static_cast<quint8>(this->password.at(this->position) + this->modifier);
            this->position = (this->position + 1) % this->password.size();
        }
        return count;
    }

private:
    NSourcePtr source;
    QByteArray password;
    quint8 modifier;
    qsizetype position = 0;
};

NSourcePtr OpenPart(const NFileReaderPtr& file, const NArjHeader& header)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, header.dataOffset, header.packedSize);
    if((header.flags & FLAG_ENCRYPTED) != 0)
    {
        source = std::make_unique<NArjCipherSource>(std::move(source), file->GetPassword().toLatin1(), header.passwordModifier);
    }
    switch(static_cast<NArjMethod>(header.method))
    {
    case NArjMethod::STORE:
        break;
    case NArjMethod::BEST:
    case NArjMethod::NORMAL:
    case NArjMethod::FAST:
        source = std::make_unique<NLzhDecoder>(MakeInput(std::move(source)), WINDOW_SIZE, OFFSET_SYMBOLS, OFFSET_COUNT_BITS, header.size);
        break;
    case NArjMethod::FASTEST:
        source = std::make_unique<NArjFastDecoder>(MakeInput(std::move(source)), WINDOW_SIZE, header.size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("ARJ %1").arg(header.method));
    }
    return source;
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, const NArjItem& item)
{
    constexpr quint8 HOST_UNIX = 2;
    constexpr quint8 HOST_NEXT = 8;
    const NArjHeader& header = item.header;
    const bool isUnix = header.host == HOST_UNIX || header.host == HOST_NEXT;
    if(header.type != NArjType::BINARY && header.type != NArjType::TEXT && header.type != NArjType::DIRECTORY)
    {
        return; // labels
    }
    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(header.name, 0, NNameDecoder::MS_DOS);
    entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    entry.modified = isUnix ? NTimeDecoder::FromUnix(header.time) : NTimeDecoder::FromDos(header.time);
    entry.isDirectory = header.type == NArjType::DIRECTORY;
    if(entry.isDirectory)
    {
        reader.AddEntry(std::move(entry));
        return;
    }
    constexpr quint32 PERMISSION_MASK = 0777; // the bits above are not those of Unix
    entry.isExecutable = isUnix && NUnixMode(header.mode & PERMISSION_MASK).IsExecutable();

    entry.isEncrypted = (header.flags & FLAG_ENCRYPTED) != 0;
    quint64 size = 0;
    std::vector<NStreamPart> parts;
    for(const NArjHeader& part : item.parts)
    {
        size += part.size;
        parts.push_back({ [file, part]
                          {
                              NSourcePtr source = OpenPart(file, part);
                              return source;
                          },
                          part.size, part.crc });
    }
    entry.size = static_cast<qint64>(size);
    reader.AddFile(std::move(entry), size, std::nullopt, [parts = std::move(parts)]
                   {
                       NSourcePtr source = NJoinedSource::OpenParallel(parts);
                       return source;
                   });
}

std::optional<quint64> FindStart(const NFileReader& file)
{
    std::optional<quint64> start;
    if(IsMainHeader(file, 0))
    {
        start = 0;
    }
    else
    {
        start = NProgramFile::FindArchive(file, GetMagic(), [&file](quint64 offset)
                                          {
                                              const bool isValid = IsMainHeader(file, offset);
                                              return isValid;
                                          });
    }
    return start;
}

// Starts over with the first volume if the user opened another one.
void OpenFirstVolume(NFileReader& file)
{
    static const QRegularExpression PATTERN(QStringLiteral("\\.a\\d\\d$"), QRegularExpression::CaseInsensitiveOption);
    const QString path = file.GetPath();
    if(PATTERN.match(path).hasMatch())
    {
        const QString first = path.chopped(3) + QStringLiteral("arj");
        if(!QFile::exists(first))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, first.section(QLatin1Char('/'), -1));
        }
        file.Clear();
        file.AddPart(first);
    }
}

// Appends the next volume and returns where it starts.
quint64 AddVolume(NFileReader& file, int number)
{
    const QString path = file.GetPath();
    const QString next = path.first(path.lastIndexOf(QLatin1Char('.'))) + QStringLiteral(".a%1").arg(number, 2, 10, QLatin1Char('0'));
    if(!QFile::exists(next))
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, next.section(QLatin1Char('/'), -1));
    }
    const quint64 offset = file.GetSize();
    file.AddPart(next);
    if(!IsMainHeader(file, offset))
    {
        ThrowDamaged();
    }
    return offset;
}

void ReadItems(NFileReader& file, std::vector<NArjItem>& items)
{
    quint64 offset = FindStart(file).value_or(0);
    int volume = 0;
    bool isContinued = true;
    while(isContinued)
    {
        isContinued = false;
        const std::optional<NArjHeader> mainHeader = ReadHeader(file, offset);
        if(!mainHeader)
        {
            ThrowDamaged();
        }
        offset = mainHeader->dataOffset;
        while(const std::optional<NArjHeader> header = ReadHeader(file, offset))
        {
            offset = header->dataOffset + header->packedSize;
            isContinued = (header->flags & FLAG_VOLUME) != 0;
            if((header->flags & FLAG_CONTINUED) == 0)
            {
                items.push_back({ *header, {} });
            }
            else if(items.empty() || items.back().header.name != header->name)
            {
                ThrowDamaged();
            }
            items.back().parts.push_back(*header);
        }
        if(isContinued)
        {
            volume++;
            offset = AddVolume(file, volume);
        }
    }
}

}

QStringList NArjFormat::GetSuffixes() const
{
    return { QStringLiteral("arj") };
}

bool NArjFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindStart(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NArjFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    std::vector<NArjItem> items;
    OpenFirstVolume(*file);
    try
    {
        ReadItems(*file, items);
    }
    catch(const NArchiveError& error)
    {
        const bool isUsable = !items.empty() && (error.GetKind() == NArchiveErrorKind::DAMAGED || error.GetKind() == NArchiveErrorKind::MISSING_VOLUME);
        if(!isUsable)
        {
            throw;
        }
        reader->SetListError(error);
    }
    for(const NArjItem& item : items)
    {
        AddItem(*reader, file, item);
    }
    return reader;
}

}
