#include "NVmdkImage.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QtEndian>

#include "NByteParser.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NVirtualDisk.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = NVirtualDisk::SECTOR_SIZE;
constexpr quint64 MAX_TABLE_SIZE = 64 * 1024 * 1024;
constexpr quint64 MAX_TEXT_SIZE = 1024 * 1024;
constexpr quint64 PACKED_HEAD_SIZE = 12; // in front of each packed block: its place and its size
constexpr QLatin1StringView TEXT_MARK{ "# Disk DescriptorFile" };
constexpr QLatin1StringView MARK{ "KDMV" };
constexpr QLatin1StringView SERVER_MARK{ "COWD" };

// A file with a table of its blocks
struct NSparse
{
    quint64 size = 0;
    quint64 blockSize = 0;
    quint64 textStart = 0;
    quint64 textSize = 0;
    quint64 perTable = 0;
    quint64 listStart = 0;
    bool hasZeros = false; // The place 1 stands for zeros.
    bool isPacked = false;
};

[[nodiscard]] quint64 ToBytes(quint64 sectors)
{
    constexpr quint64 MAX_SECTORS = std::numeric_limits<quint64>::max() / SECTOR_SIZE;
    if(sectors > MAX_SECTORS)
    {
        ThrowDamaged();
    }
    return sectors * SECTOR_SIZE;
}

[[nodiscard]] NSparse ReadServerHead(const NFileReader& file)
{
    constexpr quint64 PER_TABLE = 4096;
    constexpr quint64 HEAD_SIZE = 28;
    NByteParser fields(file.ReadBlock(0, HEAD_SIZE));
    fields.Skip(3 * sizeof(quint32)); // mark, version, and flags
    NSparse sparse;
    sparse.size = ToBytes(fields.ReadLe32());
    sparse.blockSize = ToBytes(fields.ReadLe32());
    sparse.listStart = ToBytes(fields.ReadLe32());
    sparse.perTable = PER_TABLE;
    return sparse;
}

[[nodiscard]] NSparse ReadHead(const NFileReader& file)
{
    constexpr quint64 AT_END = std::numeric_limits<quint64>::max();
    constexpr quint64 FOOTER_OFFSET = 1024; // from the end of the file
    constexpr quint64 METHOD_OFFSET = 77;
    constexpr quint32 HAS_ZEROS = 1 << 2;
    constexpr quint32 IS_PACKED = 1 << 16;
    constexpr quint32 HAS_MARKS = 1 << 17;
    constexpr quint32 KNOWN_FLAGS = 7 | IS_PACKED | HAS_MARKS;
    constexpr quint32 NEWEST = 3;
    if(file.Peek(0, static_cast<size_t>(SERVER_MARK.size())) == SERVER_MARK)
    {
        const NSparse sparse = ReadServerHead(file);
        return sparse;
    }
    QByteArray bytes = file.ReadBlock(0, SECTOR_SIZE);
    const auto read = [&bytes]
    {
        NByteParser fields(bytes);
        fields.Skip(4);
        const quint32 version = fields.ReadLe32();
        const quint32 flags = fields.ReadLe32();
        if(!bytes.startsWith(QByteArrayView(MARK)) || version == 0)
        {
            ThrowDamaged();
        }
        if(version > NEWEST || (flags & ~KNOWN_FLAGS) != 0)
        {
            ThrowUnsupported(QStringLiteral("VMDK %1, %2").arg(version).arg(flags, 0, 16));
        }
        NSparse sparse;
        sparse.size = ToBytes(fields.ReadLe64());
        sparse.blockSize = ToBytes(fields.ReadLe64());
        sparse.textStart = ToBytes(fields.ReadLe64());
        sparse.textSize = ToBytes(fields.ReadLe64());
        sparse.perTable = fields.ReadLe32();
        fields.Skip(sizeof(quint64)); // a copy of the list
        sparse.listStart = fields.ReadLe64();
        sparse.hasZeros = (flags & HAS_ZEROS) != 0;
        sparse.isPacked = (flags & IS_PACKED) != 0;
        fields.Seek(METHOD_OFFSET);
        if(sparse.isPacked && fields.ReadLe16() != 1)
        {
            ThrowUnsupported(QStringLiteral("VMDK"));
        }
        return sparse;
    };
    NSparse sparse = read();
    if(sparse.listStart == AT_END)
    {
        const NSparse first = sparse;
        bytes = file.ReadBlock(file.GetSize() - std::min(file.GetSize(), FOOTER_OFFSET), SECTOR_SIZE);
        sparse = read();
        sparse.textStart = first.textStart;
        sparse.textSize = first.textSize;
    }
    sparse.listStart = ToBytes(sparse.listStart);
    return sparse;
}

[[nodiscard]] std::vector<quint8> Unpack(const QByteArray& packed, size_t size)
{
    std::vector<quint8> plain(size);
    plain.resize(NGamePack::OpenZlib(std::make_unique<NMemorySource>(packed))->ReadFully(plain.data(), plain.size()));
    return plain;
}

// Adds the next size bytes of the disk from a file with a table.
void AddSparse(NDiskMap& map, const NFileReaderPtr& file, const NSparse& sparse, quint64 size)
{
    const quint64 blockCount = NVirtualDisk::CountBlocks(size, sparse.blockSize);
    const quint64 end = map.Remaining() - std::min(size, map.Remaining());
    if(sparse.perTable == 0 || sparse.perTable > MAX_TABLE_SIZE / sizeof(quint32) || size > map.Remaining())
    {
        ThrowDamaged();
    }
    const quint64 tableCount = (blockCount - 1) / sparse.perTable + 1;
    NByteParser list(file->ReadBlock(sparse.listStart, tableCount * sizeof(quint32)));
    for(quint64 index = 0; index < tableCount; index++)
    {
        const quint64 tableStart = list.ReadLe32() * SECTOR_SIZE;
        const quint64 left = map.Remaining() - end;
        const quint64 count = std::min(sparse.perTable, (left - 1) / sparse.blockSize + 1);
        if(tableStart == 0)
        {
            map.AddBase(std::min(left, count * sparse.blockSize));
            continue;
        }
        NByteParser table(file->ReadBlock(tableStart, count * sizeof(quint32)));
        for(quint64 block = 0; block < count; block++)
        {
            const quint32 place = table.ReadLe32();
            const quint64 blockLeft = std::min(sparse.blockSize, map.Remaining() - end);
            const quint64 offset = place * SECTOR_SIZE;
            if(place == 0)
            {
                map.AddBase(blockLeft);
            }
            else if(place == 1 && sparse.hasZeros)
            {
                map.AddFill(blockLeft);
            }
            else if(sparse.isPacked)
            {
                const quint32 packedSize = qFromLittleEndian<quint32>(file->ReadBlock(offset + sizeof(quint64), sizeof(quint32)).constData());
                map.AddPacked({ offset + PACKED_HEAD_SIZE, packedSize }, sparse.blockSize, blockLeft);
            }
            else
            {
                map.AddOther(file, offset, blockLeft);
            }
        }
    }
}

// The value of a line in the description, without quotes
[[nodiscard]] QString GetValue(const QString& text, const QString& name)
{
    const QRegularExpression pattern(QStringLiteral("^\\s*%1\\s*=\\s*\"?([^\"\\r\\n]*)\"?").arg(name), QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    const QString value = pattern.match(text).captured(1).trimmed();
    return value;
}

void SetBase(NDiskMap& map, const NFileReader& file, const QString& text, unsigned depth)
{
    const QString id = GetValue(text, QStringLiteral("parentCID"));
    if(!id.isEmpty() && id.compare(QLatin1StringView("ffffffff"), Qt::CaseInsensitive) != 0)
    {
        map.SetBase(NVirtualDisk::OpenBase(file, GetValue(text, QStringLiteral("parentFileNameHint")), depth));
    }
}

// A text with the names of the files that the disk is made of
[[nodiscard]] NDiskMap ReadText(const NFileReaderPtr& file, unsigned depth)
{
    static const QRegularExpression PATTERN(QStringLiteral("^\\s*(?:RW|RDONLY|NOACCESS)\\s+(\\d+)\\s+(\\w+)(?:\\s+\"([^\"]*)\"(?:\\s+(\\d+))?)?"), QRegularExpression::MultilineOption);
    struct NPart
    {
        quint64 size = 0;
        quint64 offset = 0;
        QString kind;
        QString name;
    };
    const QString text = QString::fromUtf8(file->ReadBlock(0, std::min(file->GetSize(), MAX_TEXT_SIZE)));
    std::vector<NPart> parts;
    quint64 size = 0;
    QRegularExpressionMatchIterator matches = PATTERN.globalMatch(text);
    while(matches.hasNext())
    {
        const QRegularExpressionMatch match = matches.next();
        const quint64 partSize = ToBytes(match.captured(1).toULongLong());
        parts.push_back({ partSize, ToBytes(match.captured(4).toULongLong()), match.captured(2).toUpper(), match.captured(3) });
        if(partSize == 0 || partSize > std::numeric_limits<quint64>::max() - size)
        {
            ThrowDamaged();
        }
        size += partSize;
    }
    if(parts.empty())
    {
        ThrowDamaged();
    }
    NDiskMap map(file, size);
    SetBase(map, *file, text, depth);
    for(const NPart& part : parts)
    {
        if(part.kind == QLatin1StringView("ZERO"))
        {
            map.AddFill(part.size);
            continue;
        }
        const QString path = NGamePack::GetNeighbor(*file, part.name);
        if(part.name.isEmpty() || !QFileInfo(path).isFile())
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QFileInfo(path).fileName());
        }
        const auto data = std::make_shared<NFileReader>(path);
        const bool isPlain = part.kind == QLatin1StringView("FLAT") || part.kind == QLatin1StringView("VMFS");
        if(isPlain)
        {
            map.AddOther(data, part.offset, part.size);
            continue;
        }
        const NSparse sparse = ReadHead(*data);
        if(sparse.isPacked || data->GetPath() == file->GetPath())
        {
            ThrowDamaged();
        }
        AddSparse(map, data, sparse, part.size);
    }
    return map;
}

}

bool NVmdkImage::IsMatch(const QByteArray& head)
{
    return head.startsWith(QByteArrayView(MARK)) || head.startsWith(QByteArrayView(SERVER_MARK)) || head.startsWith(QByteArrayView(TEXT_MARK));
}

NDiskMap NVmdkImage::Read(const NFileReaderPtr& file, unsigned depth)
{
    std::optional<NDiskMap> map;
    if(file->Peek(0, static_cast<size_t>(TEXT_MARK.size())) == TEXT_MARK)
    {
        map = ReadText(file, depth);
        return std::move(*map);
    }
    const NSparse sparse = ReadHead(*file);
    if(sparse.textSize == 0)
    {
        // A part of a split disk: the file with the list has the same name without the number.
        static const QRegularExpression PART_NAME(QStringLiteral("-(?:s\\d+|delta)(\\.vmdk)$"), QRegularExpression::CaseInsensitiveOption);
        const QString path = QString(file->GetPath()).replace(PART_NAME, QStringLiteral("\\1"));
        if(path != file->GetPath() && QFileInfo(path).isFile())
        {
            const auto whole = std::make_shared<NFileReader>(path);
            if(whole->Peek(0, static_cast<size_t>(TEXT_MARK.size())) == TEXT_MARK)
            {
                map = ReadText(whole, depth);
                return std::move(*map);
            }
        }
    }
    if(sparse.size == 0)
    {
        ThrowDamaged();
    }
    map.emplace(file, sparse.size);
    map->SetUnpack(Unpack);
    if(sparse.textSize > 0)
    {
        SetBase(*map, *file, QString::fromUtf8(file->ReadBlock(sparse.textStart, std::min(sparse.textSize, MAX_TEXT_SIZE))), depth);
    }
    AddSparse(*map, file, sparse, sparse.size);
    return std::move(*map);
}

}
