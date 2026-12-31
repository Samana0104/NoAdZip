#include "NRar4Parser.h"

#include <QtEndian>

#include "NChainSource.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SALT_SIZE = 8;
constexpr quint64 BASE_SIZE = 7; // checksum, type, flags, size

constexpr quint8 TYPE_MAIN = 0x73;
constexpr quint8 TYPE_FILE = 0x74;
constexpr quint8 TYPE_SERVICE = 0x7A;
constexpr quint8 TYPE_END = 0x7B;

constexpr quint16 FLAG_HAS_DATA = 0x8000;

constexpr quint16 MAIN_VOLUME = 0x0001;
constexpr quint16 MAIN_SOLID = 0x0008;
constexpr quint16 MAIN_NEW_NAMES = 0x0010;
constexpr quint16 MAIN_ENCRYPTED = 0x0080;
constexpr quint16 MAIN_FIRST = 0x0100;

constexpr quint16 FILE_SPLIT_BEFORE = 0x0001;
constexpr quint16 FILE_SPLIT_AFTER = 0x0002;
constexpr quint16 FILE_ENCRYPTED = 0x0004;
constexpr quint16 FILE_SOLID = 0x0010;
constexpr quint16 FILE_WINDOW_MASK = 0x00E0;
constexpr unsigned FILE_WINDOW_SHIFT = 5;
constexpr quint16 FILE_LARGE = 0x0100;
constexpr quint16 FILE_UNICODE = 0x0200;
constexpr quint16 FILE_SALT = 0x0400;
constexpr quint16 FILE_EXTRA_TIME = 0x1000;

constexpr quint16 END_HAS_NEXT = 0x0001;

}

NRar4Parser::NRar4Parser(const NFileReader& file, quint64 offset, NKeyMaker& keys)
    : file(file)
    , offset(offset)
    , keys(keys)
{
}

NRarVolume NRar4Parser::Parse()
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
        if(this->isEncrypted && this->volume.items.empty())
        {
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD); // the headers make no sense
        }
        this->volume.error = error;
    }
    if(!this->volume.items.empty() && this->volume.items.back().isSplitAfter)
    {
        this->volume.isLast = false;
    }
    return std::move(this->volume);
}

QByteArray NRar4Parser::ReadHeaderData(quint64& dataOffset) const
{
    constexpr qsizetype SIZE_POS = 5;
    constexpr quint64 BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
    const auto getSize = [](const QByteArray& start)
    {
        const quint16 size = qFromLittleEndian<quint16>(start.constData() + SIZE_POS);
        if(size < BASE_SIZE)
        {
            ThrowDamaged();
        }
        return quint64{ size };
    };
    QByteArray data;
    if(this->isEncrypted)
    {
        const QByteArray salt = this->file.ReadBlock(this->offset, SALT_SIZE);
        const NKeyMaker::NRar3Keys key = this->keys.MakeRar3(this->file.GetPassword(), salt);
        const auto decrypt = [&key, this](quint64 size)
        {
            const QByteArray packed = this->file.ReadBlock(this->offset + SALT_SIZE, size);
            NChainSource source(std::make_unique<NMemorySource>(packed), key.key, key.startBlock);
            QByteArray plain(packed.size(), Qt::Uninitialized);
            static_cast<void>(source.ReadFully(reinterpret_cast<quint8*>(plain.data()), static_cast<size_t>(plain.size())));
            return plain;
        };
        const quint64 size = getSize(decrypt(BLOCK_SIZE));
        const quint64 paddedSize = (size + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE;
        data = decrypt(paddedSize).first(static_cast<qsizetype>(size));
        dataOffset = this->offset + SALT_SIZE + paddedSize;
    }
    else
    {
        const quint64 size = getSize(this->file.ReadBlock(this->offset, BASE_SIZE));
        data = this->file.ReadBlock(this->offset, size);
        dataOffset = this->offset + size;
    }
    return data;
}

bool NRar4Parser::ReadHeader()
{
    if(this->offset >= this->file.GetSize())
    {
        return false; // old versions write no end header
    }
    quint64 dataOffset = 0;
    const QByteArray data = ReadHeaderData(dataOffset);
    const size_t size = static_cast<size_t>(data.size());
    NByteParser parser(data);
    const quint16 check = parser.ReadLe16();
    const quint8 type = parser.ReadU8();
    const quint16 flags = parser.ReadLe16();
    parser.Skip(sizeof(quint16)); // size
    if(type == TYPE_END)
    {
        this->volume.isLast = (flags & END_HAS_NEXT) == 0;
        return false;
    }

    const bool isFile = type == TYPE_FILE || type == TYPE_SERVICE;
    const quint64 packedLow = isFile || (flags & FLAG_HAS_DATA) != 0 ? parser.ReadLe32() : 0;
    quint64 packedSize = packedLow;
    if(isFile && (flags & FILE_LARGE) != 0)
    {
        constexpr qsizetype HIGH_SIZE_POS = 32;
        NByteParser high(data);
        high.Seek(HIGH_SIZE_POS);
        packedSize |= quint64{ high.ReadLe32() } << 32;
    }
    if(type == TYPE_MAIN)
    {
        this->isEncrypted = (flags & MAIN_ENCRYPTED) != 0;
        this->volume.isVolume = (flags & MAIN_VOLUME) != 0;
        this->volume.isSolid = (flags & MAIN_SOLID) != 0;
        this->volume.hasNewNames = (flags & MAIN_NEW_NAMES) != 0;
        this->volume.isFirst = !this->volume.hasNewNames || (flags & MAIN_FIRST) != 0;
    }
    else if(type == TYPE_FILE)
    {
        const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()) + sizeof(quint16), size - sizeof(quint16));
        constexpr quint16 FILE_COMMENT = 0x0008; // the checksum does not cover an old comment
        if((crc & 0xFFFF) != check && (flags & FILE_COMMENT) == 0 && !IS_FUZZING)
        {
            ThrowDamaged();
        }
        ReadFileHeader(parser, flags, static_cast<quint32>(packedLow), dataOffset);
    }
    if(packedSize > this->file.GetSize() - std::min(dataOffset, this->file.GetSize()))
    {
        this->offset = this->file.GetSize();
        ThrowDamaged(); // cut off
    }
    this->offset = dataOffset + packedSize;
    return true;
}

void NRar4Parser::ReadFileHeader(NByteParser& parser, quint16 flags, quint32 packedLow, quint64 dataOffset)
{
    constexpr quint8 HOST_UNIX = 3;
    constexpr quint8 METHOD_STORED = 0x30;
    constexpr quint8 METHOD_BEST = 0x35;
    constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
    constexpr quint64 MIN_WINDOW_SIZE = 0x10000;
    constexpr int FIRST_VERSION_WITH_WINDOW = 20;
    NRarItem item;
    quint64 packedSize = packedLow;
    quint64 size = parser.ReadLe32();
    const quint8 host = parser.ReadU8();
    item.crc = parser.ReadLe32();
    item.entry.modified = NTimeDecoder::FromDos(parser.ReadLe32());
    item.version = parser.ReadU8();
    const quint8 method = parser.ReadU8();
    const quint16 nameSize = parser.ReadLe16();
    const quint32 attributes = parser.ReadLe32();
    if((flags & FILE_LARGE) != 0)
    {
        packedSize |= quint64{ parser.ReadLe32() } << 32;
        size |= quint64{ parser.ReadLe32() } << 32;
    }
    item.entry.path = DecodeName(parser.ReadBytes(nameSize), (flags & FILE_UNICODE) != 0);
    if((flags & FILE_ENCRYPTED) != 0)
    {
        item.encryption = NRarEncryption();
        item.entry.isEncrypted = true;
    }
    if((flags & FILE_SALT) != 0)
    {
        const QByteArray salt = parser.ReadBytes(std::min(SALT_SIZE, parser.GetLeft()));
        if(item.encryption)
        {
            item.encryption->salt = salt;
        }
    }
    if((flags & FILE_EXTRA_TIME) != 0 && parser.GetLeft() > 0)
    {
        ReadExtraTime(item.entry, parser);
    }
    if(method < METHOD_STORED || method > METHOD_BEST)
    {
        ThrowDamaged();
    }

    const quint32 windowCode = (flags & FILE_WINDOW_MASK) >> FILE_WINDOW_SHIFT;
    constexpr quint32 WINDOW_DIRECTORY = 7;
    const NUnixMode mode(host == HOST_UNIX ? attributes : 0);
    const bool hasWindow = item.version >= FIRST_VERSION_WITH_WINDOW;
    item.entry.isDirectory = (hasWindow && windowCode == WINDOW_DIRECTORY) || mode.IsDirectory() || (host < HOST_UNIX && (attributes & ATTRIBUTE_DIRECTORY) != 0);
    item.entry.isExecutable = mode.IsExecutable();
    item.entry.isLinkData = mode.IsSymLink();
    item.windowSize = MIN_WINDOW_SIZE << (hasWindow && windowCode < WINDOW_DIRECTORY ? windowCode : 0);
    item.size = size;
    item.entry.size = static_cast<qint64>(size);
    item.isStored = method == METHOD_STORED;
    item.isSolid = hasWindow ? (flags & FILE_SOLID) != 0 : this->volume.isSolid && !this->volume.items.empty();
    item.isSplitBefore = (flags & FILE_SPLIT_BEFORE) != 0;
    item.isSplitAfter = (flags & FILE_SPLIT_AFTER) != 0;
    item.extents.push_back({ dataOffset, packedSize });
    this->volume.items.push_back(std::move(item));
}

QString NRar4Parser::DecodeName(const QByteArray& name, bool isUnicode)
{
    const qsizetype end = name.indexOf('\0');
    const QByteArray plain = end >= 0 ? name.first(end) : name;
    QString path;
    if(!isUnicode || end < 0)
    {
        path = NNameDecoder::Decode(plain); // also UTF-8
    }
    else
    {
        // After the name comes how its Unicode form differs. Two bits choose how the next letter is stored.
        constexpr quint8 RUN_WITH_HIGH = 0x80;
        NByteParser parser(name.sliced(end + 1));
        const quint8 high = parser.GetLeft() > 0 ? parser.ReadU8() : 0;
        quint8 modes = 0;
        int modesLeft = 0;
        const auto addPlain = [&plain, &path](quint8 correction, quint8 highByte)
        {
            const qsizetype index = path.size();
            if(index >= plain.size())
            {
                ThrowDamaged();
            }
            const quint8 low = static_cast<quint8>(static_cast<quint8>(plain.at(index)) + correction);
            path += QChar(static_cast<char16_t>(highByte << 8 | low));
        };
        while(parser.GetLeft() > 0)
        {
            if(modesLeft == 0)
            {
                modes = parser.ReadU8();
                modesLeft = 4;
                continue;
            }
            switch(modes >> 6)
            {
            case 0:
                path += QChar(static_cast<char16_t>(parser.ReadU8()));
                break;
            case 1:
                path += QChar(static_cast<char16_t>(high << 8 | parser.ReadU8()));
                break;
            case 2:
                path += QChar(static_cast<char16_t>(parser.ReadLe16()));
                break;
            default:
            {
                const quint8 run = parser.ReadU8();
                const bool hasHigh = (run & RUN_WITH_HIGH) != 0;
                const quint8 correction = hasHigh ? parser.ReadU8() : 0;
                for(int count = (run & ~RUN_WITH_HIGH) + 2; count > 0; count--)
                {
                    addPlain(correction, hasHigh ? high : 0);
                }
                break;
            }
            }
            modes = static_cast<quint8>(modes << 2);
            modesLeft--;
        }
    }
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return path;
}

void NRar4Parser::ReadExtraTime(NArchiveEntry& entry, NByteParser& parser)
{
    // Four bits for each time. The first is the time of the last change.
    constexpr quint16 HAS_TIME = 0x8;
    constexpr quint16 ODD_SECOND = 0x4;
    constexpr quint16 BYTE_COUNT_MASK = 0x3;
    const quint16 flags = parser.ReadLe16() >> 12;
    if((flags & HAS_TIME) != 0)
    {
        // In steps of 100 ns. The lowest bytes are left out if they are zero.
        constexpr quint32 STEPS_PER_MILLISECOND = 10000;
        const quint16 byteCount = flags & BYTE_COUNT_MASK;
        quint32 fraction = 0;
        for(quint16 index = 0; index < byteCount; index++)
        {
            fraction = (fraction >> 8) | (quint32{ parser.ReadU8() } << 16);
        }
        entry.modified = entry.modified.addMSecs(((flags & ODD_SECOND) != 0 ? 1000 : 0) + fraction / STEPS_PER_MILLISECOND);
    }
}

}
