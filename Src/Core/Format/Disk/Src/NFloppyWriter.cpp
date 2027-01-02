#include "NFloppyWriter.h"

#include "NAmigaLayout.h"
#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NDiskLayout.h"
#include "NFloppyFormat.h"
#include "NMasherDecoder.h"
#include "NMasherPacker.h"
#include "NMfsBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype SECTOR_SIZE = 512;

// The only file, if it is the image of a disk
[[nodiscard]] const NPackItem* FindImage(const NPackJob& job)
{
    static const QStringList SUFFIXES{ QStringLiteral("adf"), QStringLiteral("st"), QStringLiteral("dsk"), QStringLiteral("img"), QStringLiteral("ima"), QStringLiteral("raw") };
    const QList<NPackItem> files = job.GetFiles();
    const bool isImage = files.size() == 1 && files.first().size % static_cast<quint64>(SECTOR_SIZE) == 0 && SUFFIXES.contains(files.first().path.section(QLatin1Char('.'), -1).toLower());
    return isImage ? &*std::ranges::find(job.items, false, &NPackItem::isDirectory) : nullptr;
}

[[nodiscard]] QByteArray ReadLayout(const NPackLayout& layout, const NPackInput& input)
{
    constexpr quint64 MAX_DISK = 64 * 1024 * 1024;
    if(layout.GetSize() > MAX_DISK)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray disk(static_cast<qsizetype>(layout.GetSize()), '\0');
    layout.Open(input)->ReadExact(reinterpret_cast<quint8*>(disk.data()), static_cast<size_t>(disk.size()));
    return disk;
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& bytes)
{
    return { reinterpret_cast<const quint8*>(bytes.constData()), static_cast<size_t>(bytes.size()) };
}

void WriteCopy(const QByteArray& disk, NFileWriter& out)
{
    struct NKind
    {
        qsizetype size;
        quint8 encoding;
        quint8 format;
    };
    constexpr std::array KINDS{ NKind{ 409600, 0, 0x02 }, NKind{ 819200, 1, 0x22 }, NKind{ 737280, 2, 0x22 }, NKind{ 1474560, 3, 0x22 } };
    constexpr quint8 OTHER = 4; // another size
    constexpr qsizetype MAX_NAME = 63;
    const auto kind = std::ranges::find(KINDS, disk.size(), &NKind::size);
    const QByteArray name = QByteArrayLiteral("NoAdZip");
    NByteBuilder header;
    header.AddU8(static_cast<quint8>(name.size()));
    header.AddBytes(name.leftJustified(MAX_NAME, '\0'));
    header.AddBe(static_cast<quint32>(disk.size()));
    header.AddBe(quint32{ 0 }); // no tags
    header.AddBe(NFloppyFormat::GetSum(ToSpan(disk)));
    header.AddBe(quint32{ 0 });
    header.AddU8(kind == KINDS.end() ? OTHER : kind->encoding);
    header.AddU8(kind == KINDS.end() ? KINDS.back().format : kind->format);
    header.AddBe(NFloppyFormat::COPY_MARK);
    out.Write(header.GetBytes());
    out.Write(disk);
}

void WriteTracks(const QByteArray& disk, NFileWriter& out)
{
    struct NShape
    {
        int sectors = 0;
        int sides = 0;
        int tracks = 0;
    };
    // Atari disks have 9 to 11 sectors on a track, and up to 84 tracks. Disks for PCs have 18.
    std::optional<NShape> shape;
    for(const int sides : { 2, 1 })
    {
        for(const int sectors : { 9, 10, 11, 18 })
        {
            const qsizetype tracks = disk.size() / (SECTOR_SIZE * sectors * sides);
            if(!shape && tracks >= 78 && tracks <= 84 && tracks * SECTOR_SIZE * sectors * sides == disk.size())
            {
                shape = { sectors, sides, static_cast<int>(tracks) };
            }
        }
    }
    if(!shape)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder header;
    header.AddBe(NFloppyFormat::TRACK_MARK);
    header.AddBe(static_cast<quint16>(shape->sectors));
    header.AddBe(static_cast<quint16>(shape->sides - 1));
    header.AddBe(quint16{ 0 });
    header.AddBe(static_cast<quint16>(shape->tracks - 1));
    out.Write(header.GetBytes());
    const qsizetype trackSize = shape->sectors * SECTOR_SIZE;
    for(qsizetype start = 0; start < disk.size(); start += trackSize)
    {
        constexpr qsizetype MIN_RUN = 5;
        const QByteArray track = disk.sliced(start, trackSize);
        NByteBuilder packed;
        for(qsizetype pos = 0; pos < track.size();)
        {
            qsizetype count = 1;
            while(pos + count < track.size() && track[pos + count] == track[pos])
            {
                count++;
            }
            const quint8 byte = static_cast<quint8>(track[pos]);
            if(count >= MIN_RUN || byte == NFloppyFormat::TRACK_RUN)
            {
                packed.AddU8(NFloppyFormat::TRACK_RUN);
                packed.AddU8(byte);
                packed.AddBe(static_cast<quint16>(count));
            }
            else
            {
                packed.AddBytes(track.sliced(pos, count));
            }
            pos += count;
        }
        const bool isPacked = static_cast<qsizetype>(packed.GetBytes().size()) < trackSize;
        NByteBuilder size;
        size.AddBe(static_cast<quint16>(isPacked ? static_cast<qsizetype>(packed.GetBytes().size()) : trackSize));
        out.Write(size.GetBytes());
        out.Write(isPacked ? std::span<const quint8>(packed.GetBytes()) : ToSpan(track));
    }
}

void WriteMashed(const QByteArray& disk, const NPackLevel level, NFileWriter& out)
{
    constexpr qsizetype TRACKS = 80;
    constexpr qsizetype TRACK_SIZE = 22 * SECTOR_SIZE;
    constexpr quint16 IS_HIGH_DENSITY = 0x10;
    constexpr quint16 VERSION = 111;
    constexpr quint16 FAST_FILES = 2;
    const bool isHigh = disk.size() == 2 * TRACKS * TRACK_SIZE;
    if(disk.size() != TRACKS * TRACK_SIZE && !isHigh)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const auto addCrc = [](NByteBuilder& builder, const size_t start)
    {
        const std::span<const quint8> bytes = std::span(builder.GetBytes()).subspan(start);
        builder.AddBe(NCrc16Checksum::Calculate(0, bytes.data(), bytes.size()));
    };
    NByteBuilder tracks;
    const qsizetype size = disk.size() / TRACKS;
    for(qsizetype number = 0; number < TRACKS; number++)
    {
        const std::span<const quint8> track = ToSpan(disk).subspan(static_cast<size_t>(number * size), static_cast<size_t>(size));
        const std::vector<quint8> packed = NMasherPacker::Pack(track, level);
        const bool isPacked = packed.size() < track.size();
        const std::span<const quint8> data = isPacked ? std::span<const quint8>(packed) : track;
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("TR"));
        header.AddBe(static_cast<quint16>(number));
        header.AddBe(quint16{ 0 });
        header.AddBe(static_cast<quint16>(data.size()));
        header.AddBe(static_cast<quint16>(size));
        header.AddBe(static_cast<quint16>(size));
        header.AddU8(isPacked ? NMasherPacker::FLAGS : 0);
        header.AddU8(isPacked ? NMasherPacker::METHOD : 0);
        header.AddBe(static_cast<quint16>(std::accumulate(track.begin(), track.end(), 0U)));
        header.AddBe(NCrc16Checksum::Calculate(0, data.data(), data.size()));
        addCrc(header, 0);
        tracks.AddBytes(header.GetBytes());
        tracks.AddBytes(data);
    }
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("DMS!"));
    header.AddBytes(QByteArray(6, '\0'));
    header.AddBe(isHigh ? IS_HIGH_DENSITY : quint16{ 0 });
    header.AddBe(static_cast<quint32>(QDateTime::currentSecsSinceEpoch()));
    header.AddBe(quint16{ 0 });
    header.AddBe(static_cast<quint16>(TRACKS - 1));
    header.AddBe(static_cast<quint32>(tracks.GetBytes().size()));
    header.AddBe(static_cast<quint32>(disk.size()));
    header.AddBytes(QByteArray(18, '\0')); // the computer
    header.AddBe(VERSION);
    header.AddBe(VERSION); // to unpack it
    header.AddBe(FAST_FILES);
    header.AddBe(quint16{ NMasherPacker::METHOD });
    addCrc(header, 4);
    out.Write(header.GetBytes());
    out.Write(tracks.GetBytes());
}

}

QStringList NFloppyWriter::GetSuffixes() const
{
    return { QStringLiteral("dms"), QStringLiteral("msa"), QStringLiteral("dc42") };
}

bool NFloppyWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NFloppyWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem* const image = FindImage(job);
    const bool isMashed = job.suffix == QStringLiteral("dms");
    const bool isTracks = job.suffix == QStringLiteral("msa");
    QByteArray disk;
    if(image)
    {
        disk = input.Read(*image);
    }
    else if(isMashed)
    {
        const NAmigaLayout volume(job.items, 0);
        disk = ReadLayout(volume.GetLayout(), input);
    }
    else if(isTracks)
    {
        disk = ReadLayout(NDiskLayout::Make(job, NDiskTable::NONE, true), input);
    }
    else
    {
        disk = NMfsBuilder(job, input, out).Make();
    }
    if(isMashed)
    {
        WriteMashed(disk, job.level, out);
    }
    else if(isTracks)
    {
        WriteTracks(disk, out);
    }
    else
    {
        WriteCopy(disk, out);
    }
}

}
