#include "NFloppyFormat.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NChecksum.h"
#include "NDiskVolumes.h"
#include "NFuzzMode.h"
#include "NMasherDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr quint64 MAX_DISK = 64 * 1024 * 1024;

enum class NFloppyKind
{
    NONE,
    DISK_COPY,
    TRACKS, // MSA
    MASHED  // DMS
};

[[nodiscard]] NFloppyKind FindKind(const NFileReader& file)
{
    constexpr qsizetype MAX_NAME = 63;
    constexpr qsizetype SIZE_POS = 64;
    constexpr quint64 TRACK_HEADER_SIZE = 10;
    const QByteArray head = file.Peek(0, NFloppyFormat::COPY_HEADER_SIZE);
    NFloppyKind kind = NFloppyKind::NONE;
    if(head.size() == static_cast<qsizetype>(NFloppyFormat::COPY_HEADER_SIZE) && static_cast<quint8>(head[0]) <= MAX_NAME && qFromBigEndian<quint16>(head.constData() + NFloppyFormat::COPY_HEADER_SIZE - 2) == NFloppyFormat::COPY_MARK)
    {
        const quint64 dataSize = qFromBigEndian<quint32>(head.constData() + SIZE_POS);
        const quint64 tagSize = qFromBigEndian<quint32>(head.constData() + SIZE_POS + sizeof(quint32));
        const bool isMatch = dataSize >= SECTOR_SIZE && dataSize % SECTOR_SIZE == 0 && NFloppyFormat::COPY_HEADER_SIZE + dataSize + tagSize <= file.GetSize();
        kind = isMatch ? NFloppyKind::DISK_COPY : kind;
    }
    if(head.startsWith("DMS!"))
    {
        kind = NFloppyKind::MASHED;
    }
    else if(head.size() >= static_cast<qsizetype>(TRACK_HEADER_SIZE) && qFromBigEndian<quint16>(head.constData()) == NFloppyFormat::TRACK_MARK)
    {
        constexpr quint16 MAX_SECTORS = 40;
        constexpr quint16 MAX_TRACKS = 90;
        NByteParser parser(head);
        parser.Skip(sizeof(quint16));
        const quint16 sectors = parser.ReadBe16();
        const quint16 lastSide = parser.ReadBe16();
        const quint16 first = parser.ReadBe16();
        const quint16 last = parser.ReadBe16();
        kind = sectors > 0 && sectors <= MAX_SECTORS && lastSide <= 1 && first <= last && last < MAX_TRACKS ? NFloppyKind::TRACKS : kind;
    }
    return kind;
}

QByteArray UnpackTracks(const NFileReader& file)
{
    NByteParser parser(file.ReadBlock(0, std::min(file.GetSize(), MAX_DISK)));
    parser.Skip(sizeof(quint16));
    const qsizetype trackSize = static_cast<qsizetype>(parser.ReadBe16() * SECTOR_SIZE);
    const int sides = parser.ReadBe16() + 1;
    const int first = parser.ReadBe16();
    const int last = parser.ReadBe16();
    // Tracks that are left out at the start are empty.
    QByteArray disk(first * sides * trackSize, '\0');
    for(int track = 0; track < (last - first + 1) * sides; track++)
    {
        const QByteArray packed = parser.ReadBytes(parser.ReadBe16());
        if(packed.size() == trackSize)
        {
            disk += packed;
            continue;
        }
        const qsizetype end = disk.size() + trackSize;
        NByteParser bytes(packed);
        while(disk.size() < end)
        {
            const quint8 byte = bytes.ReadU8();
            if(byte != NFloppyFormat::TRACK_RUN)
            {
                disk += static_cast<char>(byte);
                continue;
            }
            const char value = static_cast<char>(bytes.ReadU8());
            const qsizetype count = bytes.ReadBe16();
            if(count > end - disk.size())
            {
                ThrowDamaged();
            }
            disk += QByteArray(count, value);
        }
    }
    return disk;
}

QByteArray UnpackMashed(const NFileReader& file)
{
    constexpr quint64 FLAGS_POS = 10;
    constexpr quint16 IS_LOCKED = 2;
    constexpr quint16 TRACK_COUNT = 80; // Higher ones are texts of the one who made the file.
    constexpr quint16 MIN_TRACK = 2048; // Smaller ones are messages too.
    const auto getCrc = [](const QByteArray& bytes)
    {
        const quint16 crc = NCrc16Checksum::Calculate(0, reinterpret_cast<const quint8*>(bytes.constData()), static_cast<size_t>(bytes.size()));
        return crc;
    };
    NByteParser header(file.ReadBlock(0, static_cast<quint64>(NFloppyFormat::MASHER_HEADER_SIZE)));
    header.Seek(FLAGS_POS);
    std::optional<quint32> key;
    if((header.ReadBe16() & IS_LOCKED) != 0)
    {
        key = getCrc(file.GetPassword().toLatin1());
    }
    NMasherDecoder decoder;
    QByteArray disk;
    for(quint64 pos = static_cast<quint64>(NFloppyFormat::MASHER_HEADER_SIZE); pos + static_cast<quint64>(NFloppyFormat::MASHER_TRACK_SIZE) <= file.GetSize();)
    {
        NByteParser head(file.ReadBlock(pos, static_cast<quint64>(NFloppyFormat::MASHER_TRACK_SIZE)));
        if(head.ReadBytes(2) != "TR")
        {
            break; // something that was added to the file
        }
        const quint16 number = head.ReadBe16();
        head.Skip(sizeof(quint16));
        const quint16 packedSize = head.ReadBe16();
        NMasherDecoder::NTrack track;
        track.middleSize = head.ReadBe16();
        track.size = head.ReadBe16();
        track.flags = head.ReadU8();
        track.method = head.ReadU8();
        const quint16 sum = head.ReadBe16();
        const quint16 crc = head.ReadBe16();
        pos += static_cast<quint64>(NFloppyFormat::MASHER_TRACK_SIZE);
        QByteArray packed = file.ReadBlock(pos, packedSize);
        pos += packedSize;
        if(!IS_FUZZING && getCrc(packed) != crc)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        if(key && number != TRACK_COUNT)
        {
            for(char& byte : packed)
            {
                const quint8 stored = static_cast<quint8>(byte);
                byte = static_cast<char>(stored ^ *key);
                *key = ((*key >> 1) + stored) & 0xFFFF;
            }
        }
        if(number >= TRACK_COUNT || track.size <= MIN_TRACK)
        {
            continue;
        }
        std::vector<quint8> plain;
        quint16 plainSum = 0;
        try
        {
            plain = decoder.Unpack(track, packed);
            plainSum = static_cast<quint16>(std::accumulate(plain.begin(), plain.end(), 0U));
        }
        catch(const NArchiveError& error)
        {
            if(!key || error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
        }
        if(!IS_FUZZING && plainSum != sum)
        {
            throw NArchiveError(key ? NArchiveErrorKind::WRONG_PASSWORD : NArchiveErrorKind::CHECKSUM);
        }
        disk.append(reinterpret_cast<const char*>(plain.data()), static_cast<qsizetype>(plain.size()));
        if(static_cast<quint64>(disk.size()) > MAX_DISK)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    if(disk.isEmpty())
    {
        ThrowDamaged();
    }
    return disk;
}

// The disk without the header. Programs that change a disk leave its old sum there, so the sum says nothing.
QByteArray ReadCopy(const NFileReader& file)
{
    constexpr quint64 SIZE_POS = 64;
    NByteParser header(file.ReadBlock(0, NFloppyFormat::COPY_HEADER_SIZE));
    header.Seek(SIZE_POS);
    const quint32 size = header.ReadBe32();
    if(size > MAX_DISK)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray disk = file.ReadBlock(NFloppyFormat::COPY_HEADER_SIZE, size);
    return disk;
}

}

QStringList NFloppyFormat::GetSuffixes() const
{
    return { QStringLiteral("dms"), QStringLiteral("msa"), QStringLiteral("dc42"), QStringLiteral("image") };
}

bool NFloppyFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindKind(file) != NFloppyKind::NONE;
    return isMatch;
}

NArchiveReaderPtr NFloppyFormat::Open(const NFileReaderPtr& file) const
{
    QByteArray disk;
    switch(FindKind(*file))
    {
    case NFloppyKind::DISK_COPY:
        disk = ReadCopy(*file);
        break;
    case NFloppyKind::TRACKS:
        disk = UnpackTracks(*file);
        break;
    case NFloppyKind::MASHED:
        disk = UnpackMashed(*file);
        break;
    case NFloppyKind::NONE:
        ThrowDamaged();
    }
    const auto read = [disk](const quint64 offset, quint8* const out, const size_t size)
    {
        const QByteArrayView part = QByteArrayView(disk).sliced(static_cast<qsizetype>(std::min(offset, static_cast<quint64>(disk.size()))));
        const size_t count = std::min(size, static_cast<size_t>(part.size()));
        std::memcpy(out, part.data(), count);
        return count;
    };
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(std::make_shared<NFileReader>(file, static_cast<quint64>(disk.size()), read), std::nullopt);
    return reader;
}

quint32 NFloppyFormat::GetSum(const std::span<const quint8> data)
{
    quint32 sum = 0;
    for(size_t pos = 0; pos + 1 < data.size(); pos += sizeof(quint16))
    {
        sum = std::rotr(sum + qFromBigEndian<quint16>(data.data() + pos), 1);
    }
    return sum;
}

}
