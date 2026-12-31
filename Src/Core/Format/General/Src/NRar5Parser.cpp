#include "NRar5Parser.h"

#include "NChainSource.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_HEADER_SIZE = 2 * 1024 * 1024;

constexpr quint64 TYPE_MAIN = 1;
constexpr quint64 TYPE_FILE = 2;
constexpr quint64 TYPE_ENCRYPTION = 4;
constexpr quint64 TYPE_END = 5;

constexpr quint64 FLAG_EXTRA = 0x01;
constexpr quint64 FLAG_DATA = 0x02;
constexpr quint64 FLAG_SPLIT_BEFORE = 0x08;
constexpr quint64 FLAG_SPLIT_AFTER = 0x10;

}

NRar5Parser::NRar5Parser(const NFileReader& file, quint64 offset, NKeyMaker& keys)
    : file(file)
    , offset(offset)
    , keys(keys)
{
}

NRarVolume NRar5Parser::Parse()
{
    try
    {
        while(ReadHeader())
        {
        }
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        this->volume.error = error;
    }
    if(!this->volume.items.empty() && this->volume.items.back().isSplitAfter)
    {
        this->volume.isLast = false;
    }
    return std::move(this->volume);
}

quint64 NRar5Parser::ReadNumber(NByteParser& parser)
{
    // Seven bits in each byte, the lowest first. The highest bit says that more bytes follow.
    constexpr unsigned MAX_SHIFT = 63;
    quint64 value = 0;
    unsigned shift = 0;
    quint8 next = 0;
    do
    {
        if(shift > MAX_SHIFT)
        {
            ThrowDamaged();
        }
        next = parser.ReadU8();
        value |= quint64{ next & 0x7FU } << shift;
        shift += 7;
    } while((next & 0x80) != 0);
    return value;
}

quint64 NRar5Parser::GetHeaderSize(const QByteArray& start)
{
    NByteParser parser(start);
    parser.Skip(sizeof(quint32));
    const quint64 size = ReadNumber(parser);
    if(size == 0 || size > MAX_HEADER_SIZE)
    {
        ThrowDamaged();
    }
    return parser.GetPos() + size;
}

QByteArray NRar5Parser::ReadHeaderData(quint64& dataOffset) const
{
    constexpr quint64 BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
    QByteArray data;
    if(this->headerKey.isEmpty())
    {
        const quint64 size = GetHeaderSize(this->file.Peek(this->offset, BLOCK_SIZE));
        data = this->file.ReadBlock(this->offset, size);
        dataOffset = this->offset + size;
    }
    else
    {
        const QByteArray startBlock = this->file.ReadBlock(this->offset, BLOCK_SIZE);
        const quint64 start = this->offset + BLOCK_SIZE;
        const auto decrypt = [this, &startBlock, start](quint64 size)
        {
            const QByteArray packed = this->file.ReadBlock(start, size);
            NChainSource source(std::make_unique<NMemorySource>(packed), this->headerKey, startBlock);
            QByteArray plain(packed.size(), Qt::Uninitialized);
            static_cast<void>(source.ReadFully(reinterpret_cast<quint8*>(plain.data()), static_cast<size_t>(plain.size())));
            return plain;
        };
        const quint64 size = GetHeaderSize(decrypt(BLOCK_SIZE));
        const quint64 paddedSize = (size + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE;
        data = decrypt(paddedSize).first(static_cast<qsizetype>(size));
        dataOffset = start + paddedSize;
    }
    return data;
}

bool NRar5Parser::ReadHeader()
{
    if(this->offset >= this->file.GetSize())
    {
        return false;
    }
    quint64 dataOffset = 0;
    const QByteArray data = ReadHeaderData(dataOffset);
    NByteParser parser(data);
    const quint32 check = parser.ReadLe32();
    if(NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()) + sizeof(quint32), static_cast<size_t>(data.size()) - sizeof(quint32)) != check && !IS_FUZZING)
    {
        ThrowDamaged();
    }
    static_cast<void>(ReadNumber(parser)); // size
    const quint64 type = ReadNumber(parser);
    const quint64 flags = ReadNumber(parser);
    const quint64 extraSize = (flags & FLAG_EXTRA) != 0 ? ReadNumber(parser) : 0;
    const quint64 dataSize = (flags & FLAG_DATA) != 0 ? ReadNumber(parser) : 0;
    if(extraSize > parser.GetLeft())
    {
        ThrowDamaged();
    }
    if(type == TYPE_ENCRYPTION)
    {
        ReadEncryptionHeader(parser);
    }
    if(type == TYPE_END)
    {
        constexpr quint64 END_HAS_NEXT = 0x01;
        this->volume.isLast = (ReadNumber(parser) & END_HAS_NEXT) == 0;
        return false;
    }
    if(type == TYPE_MAIN)
    {
        ReadMainHeader(parser);
    }
    else if(type == TYPE_FILE)
    {
        NRarItem item = ReadFileHeader(parser);
        item.isSplitBefore = (flags & FLAG_SPLIT_BEFORE) != 0;
        item.isSplitAfter = (flags & FLAG_SPLIT_AFTER) != 0;
        item.extents.push_back({ dataOffset, dataSize });
        ReadExtras(item, NByteParser(data.last(static_cast<qsizetype>(extraSize))));
        this->volume.items.push_back(std::move(item));
    }
    if(dataSize > this->file.GetSize() - std::min(dataOffset, this->file.GetSize()))
    {
        ThrowDamaged(); // cut off
    }
    this->offset = dataOffset + dataSize;
    return true;
}

void NRar5Parser::ReadEncryptionHeader(NByteParser& parser)
{
    constexpr quint64 FLAG_CHECK = 0x01;
    constexpr quint64 SALT_SIZE = 16;
    constexpr quint64 CHECK_SIZE = 8;
    if(ReadNumber(parser) != 0)
    {
        ThrowUnsupported(QStringLiteral("RAR AES"));
    }
    const bool hasCheck = (ReadNumber(parser) & FLAG_CHECK) != 0;
    const quint8 roundBits = parser.ReadU8();
    const QByteArray salt = parser.ReadBytes(SALT_SIZE);
    const NKeyMaker::NRar5Keys made = this->keys.MakeRar5(this->file.GetPassword(), salt, roundBits);
    if(hasCheck && parser.ReadBytes(CHECK_SIZE) != made.check)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    this->headerKey = made.key;
}

void NRar5Parser::ReadMainHeader(NByteParser& parser)
{
    constexpr quint64 MAIN_VOLUME = 0x01;
    constexpr quint64 MAIN_NUMBER = 0x02;
    constexpr quint64 MAIN_SOLID = 0x04;
    const quint64 flags = ReadNumber(parser);
    this->volume.isVolume = (flags & MAIN_VOLUME) != 0;
    this->volume.isSolid = (flags & MAIN_SOLID) != 0;
    this->volume.isFirst = (flags & MAIN_NUMBER) == 0 || ReadNumber(parser) == 0;
}

NRarItem NRar5Parser::ReadFileHeader(NByteParser& parser)
{
    constexpr quint64 FILE_DIRECTORY = 0x01;
    constexpr quint64 FILE_TIME = 0x02;
    constexpr quint64 FILE_CRC = 0x04;
    constexpr quint64 FILE_UNKNOWN_SIZE = 0x08;
    constexpr quint64 HOST_UNIX = 1;
    constexpr quint64 MAX_NAME_SIZE = 65536;
    NRarItem item;
    const quint64 flags = ReadNumber(parser);
    const quint64 size = ReadNumber(parser);
    const quint64 attributes = ReadNumber(parser);
    if((flags & FILE_TIME) != 0)
    {
        item.entry.modified = NTimeDecoder::FromUnix(parser.ReadLe32());
    }
    if((flags & FILE_CRC) != 0)
    {
        item.crc = parser.ReadLe32();
    }
    const quint64 packing = ReadNumber(parser);
    const quint64 host = ReadNumber(parser);
    const quint64 nameSize = ReadNumber(parser);
    if(nameSize == 0 || nameSize > MAX_NAME_SIZE || size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
    {
        ThrowDamaged();
    }
    item.entry.path = QString::fromUtf8(parser.ReadBytes(nameSize));
    item.entry.isDirectory = (flags & FILE_DIRECTORY) != 0;
    item.entry.isExecutable = !item.entry.isDirectory && host == HOST_UNIX && NUnixMode(static_cast<quint32>(attributes)).IsExecutable();
    const bool isSizeKnown = (flags & FILE_UNKNOWN_SIZE) == 0;
    item.size = isSizeKnown ? std::optional(size) : std::nullopt;
    item.entry.size = isSizeKnown ? static_cast<qint64>(size) : NArchiveEntry::UNKNOWN_SIZE;

    // Bits 0 to 5: version, 6: solid, 7 to 9: method, from 10: size of the window
    constexpr quint64 COMPATIBLE = 1U << 20; // a large window, but the codes of RAR 5
    constexpr quint64 MIN_WINDOW_SIZE = 128 * 1024;
    const quint64 version = packing & 0x3F;
    item.isSolid = ((packing >> 6) & 1) != 0;
    item.isStored = ((packing >> 7) & 7) == 0;
    if(version == 0)
    {
        item.version = 50;
        item.windowSize = MIN_WINDOW_SIZE << ((packing >> 10) & 0xF);
    }
    else if(version == 1)
    {
        item.version = (packing & COMPATIBLE) != 0 ? 50 : 70;
        item.windowSize = MIN_WINDOW_SIZE << ((packing >> 10) & 0x1F);
        item.windowSize += item.windowSize / 32 * ((packing >> 15) & 0x1F);
    }
    else
    {
        item.version = NRarItem::VERSION_UNKNOWN;
    }
    return item;
}

void NRar5Parser::ReadExtras(NRarItem& item, NByteParser parser)
{
    while(parser.GetLeft() > 0)
    {
        const quint64 size = ReadNumber(parser);
        if(size == 0 || size > parser.GetLeft())
        {
            break; // nothing in here is needed to unpack the file
        }
        NByteParser record(parser.ReadBytes(size));
        const quint64 type = ReadNumber(record);
        ReadExtra(item, type, record);
    }
}

void NRar5Parser::ReadExtra(NRarItem& item, quint64 type, NByteParser& parser)
{
    constexpr quint64 EXTRA_ENCRYPTION = 1;
    constexpr quint64 EXTRA_HASH = 2;
    constexpr quint64 EXTRA_TIME = 3;
    constexpr quint64 EXTRA_VERSION = 4;
    constexpr quint64 EXTRA_LINK = 5;
    switch(type)
    {
    case EXTRA_ENCRYPTION:
    {
        constexpr quint64 FLAG_CHECK = 0x01;
        constexpr quint64 FLAG_MAC = 0x02;
        constexpr quint64 BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
        constexpr quint64 CHECK_SIZE = 8;
        item.entry.isEncrypted = true;
        NRarEncryption& encryption = item.encryption.emplace();
        const quint64 version = ReadNumber(parser);
        if(version != 0)
        {
            item.version = NRarItem::VERSION_UNKNOWN;
            break;
        }
        const quint64 flags = ReadNumber(parser);
        encryption.hasMac = (flags & FLAG_MAC) != 0;
        encryption.roundBits = parser.ReadU8();
        encryption.salt = parser.ReadBytes(BLOCK_SIZE);
        encryption.startBlock = parser.ReadBytes(BLOCK_SIZE);
        encryption.check = (flags & FLAG_CHECK) != 0 ? parser.ReadBytes(CHECK_SIZE) : QByteArray();
        break;
    }
    case EXTRA_HASH:
    {
        constexpr quint64 HASH_BLAKE2SP = 0;
        constexpr quint64 HASH_SIZE = 32;
        if(ReadNumber(parser) == HASH_BLAKE2SP)
        {
            item.hash = parser.ReadBytes(HASH_SIZE);
        }
        break;
    }
    case EXTRA_TIME:
    {
        constexpr quint64 TIME_UNIX = 0x01;
        constexpr quint64 TIME_MODIFIED = 0x02;
        const quint64 flags = ReadNumber(parser);
        if((flags & TIME_MODIFIED) != 0)
        {
            item.entry.modified = (flags & TIME_UNIX) != 0 ? NTimeDecoder::FromUnix(parser.ReadLe32()) : NTimeDecoder::FromFileTime(parser.ReadLe64());
        }
        break;
    }
    case EXTRA_VERSION:
        static_cast<void>(ReadNumber(parser)); // flags
        item.entry.path += QLatin1Char(';') + QString::number(ReadNumber(parser));
        break;
    case EXTRA_LINK:
    {
        constexpr quint64 LINK_HARD = 4;
        constexpr quint64 LINK_COPY = 5;
        const quint64 kind = ReadNumber(parser);
        static_cast<void>(ReadNumber(parser)); // flags
        const quint64 nameSize = ReadNumber(parser);
        QString target = QString::fromUtf8(parser.ReadBytes(nameSize));
        target.replace(QLatin1Char('\\'), QLatin1Char('/'));
        item.entry.linkTarget = target;
        item.entry.isHardLink = kind == LINK_HARD || kind == LINK_COPY;
        break;
    }
    default:
        break;
    }
}

}
