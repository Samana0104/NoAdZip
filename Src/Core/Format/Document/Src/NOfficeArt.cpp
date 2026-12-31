#include "NOfficeArt.h"

#include "NByteBuilder.h"
#include "NFileSource.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

enum class NPictureKind
{
    PLAIN,  // the file as it is
    BITMAP, // without the file header
    EMF,
    WMF,
    PICT
};

struct NPicture
{
    NPictureKind kind = NPictureKind::PLAIN;
    QLatin1StringView suffix;
    NExtent data;
    bool isPacked = false;
    qint32 width = 0; // in EMU, for metafiles
    qint32 height = 0;
};

constexpr size_t RECORD_SIZE = 8; // the header: kind of picture, number of checksums, size
constexpr size_t CHECKSUM_SIZE = 16;
constexpr size_t METAFILE_SIZE = 34;
constexpr size_t MAX_HEAD_SIZE = RECORD_SIZE + 2 * CHECKSUM_SIZE + METAFILE_SIZE;

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& builder)
{
    return QByteArray(reinterpret_cast<const char*>(builder.GetBytes().data()), static_cast<qsizetype>(builder.GetBytes().size()));
}

// Reads the header of a picture. head: MAX_HEAD_SIZE bytes from offset on, or less at the end of the stream
[[nodiscard]] std::optional<NPicture> ReadPicture(const QByteArray& head, quint64 offset, quint64 streamSize)
{
    struct NRecord
    {
        quint16 kind;
        quint16 instance; // one more if there are two checksums
        NPictureKind content;
        QLatin1StringView suffix;
    };
    static constexpr std::array RECORDS{
        NRecord{ 0xF01A, 0x3D4, NPictureKind::EMF, QLatin1StringView("emf") },
        NRecord{ 0xF01B, 0x216, NPictureKind::WMF, QLatin1StringView("wmf") },
        NRecord{ 0xF01C, 0x542, NPictureKind::PICT, QLatin1StringView("pict") },
        NRecord{ 0xF01D, 0x46A, NPictureKind::PLAIN, QLatin1StringView("jpg") },
        NRecord{ 0xF01D, 0x6E2, NPictureKind::PLAIN, QLatin1StringView("jpg") },
        NRecord{ 0xF01E, 0x6E0, NPictureKind::PLAIN, QLatin1StringView("png") },
        NRecord{ 0xF01F, 0x7A8, NPictureKind::BITMAP, QLatin1StringView("bmp") },
        NRecord{ 0xF029, 0x6E4, NPictureKind::PLAIN, QLatin1StringView("tif") },
        NRecord{ 0xF02A, 0x46A, NPictureKind::PLAIN, QLatin1StringView("jpg") },
    };
    std::optional<NPicture> result;
    if(static_cast<size_t>(head.size()) < RECORD_SIZE)
    {
        return result;
    }
    NByteParser parser(head);
    const quint16 options = parser.ReadLe16();
    const quint16 kind = parser.ReadLe16();
    const quint64 size = parser.ReadLe32();
    const quint16 instance = options >> 4;
    const auto record = std::ranges::find_if(RECORDS, [kind, instance](const NRecord& candidate)
                                             {
                                                 return candidate.kind == kind && candidate.instance == (instance & ~1);
                                             });
    if(record == RECORDS.end() || (options & 0xF) != 0 || size > streamSize - offset - RECORD_SIZE)
    {
        return result;
    }
    const bool isMetafile = record->content == NPictureKind::EMF || record->content == NPictureKind::WMF || record->content == NPictureKind::PICT;
    const quint64 checksums = (instance & 1) != 0 ? 2 : 1;
    const quint64 headSize = checksums * CHECKSUM_SIZE + (isMetafile ? METAFILE_SIZE : 1);
    if(size < headSize || static_cast<quint64>(head.size()) < RECORD_SIZE + headSize)
    {
        return result;
    }
    NPicture picture;
    picture.kind = record->content;
    picture.suffix = record->suffix;
    picture.data = { offset + RECORD_SIZE + headSize, size - headSize };
    if(isMetafile)
    {
        constexpr quint64 BOUNDS_SIZE = 20; // with the unpacked size
        parser.Skip(checksums * CHECKSUM_SIZE + BOUNDS_SIZE);
        picture.width = static_cast<qint32>(parser.ReadLe32());
        picture.height = static_cast<qint32>(parser.ReadLe32());
        picture.data.size = std::min<quint64>(picture.data.size, parser.ReadLe32());
        picture.isPacked = parser.ReadU8() == 0;
    }
    result = picture;
    return result;
}

// Looks at every byte for the header of a picture, because the ways that lead to them are different in each program.
[[nodiscard]] std::vector<NPicture> FindPictures(const NFileReader& stream)
{
    constexpr size_t STEP = 256 * 1024;
    constexpr char KIND_END = '\xF0'; // the last byte of the kind of all records of drawings
    constexpr qsizetype KIND_OFFSET = 3;
    std::vector<NPicture> pictures;
    quint64 start = 0;
    while(start + RECORD_SIZE <= stream.GetSize())
    {
        const QByteArray bytes = stream.Peek(start, STEP + MAX_HEAD_SIZE);
        quint64 next = start + STEP;
        qsizetype position = 0;
        while(position < static_cast<qsizetype>(STEP))
        {
            const qsizetype found = bytes.indexOf(KIND_END, position + KIND_OFFSET);
            if(found < 0 || found - KIND_OFFSET >= static_cast<qsizetype>(STEP))
            {
                break;
            }
            position = found - KIND_OFFSET;
            const std::optional<NPicture> picture = ReadPicture(bytes.mid(position, MAX_HEAD_SIZE), start + static_cast<quint64>(position), stream.GetSize());
            if(picture)
            {
                pictures.push_back(*picture);
                next = picture->data.offset + picture->data.size;
                break;
            }
            position++;
        }
        start = next;
    }
    return pictures;
}

[[nodiscard]] QByteArray MakePicture(const NFileReaderPtr& stream, const NPicture& picture)
{
    constexpr quint64 MAX_PICTURE_SIZE = 256ULL * 1024 * 1024;
    constexpr qsizetype PICT_HEADER_SIZE = 512; // zeros
    NSourcePtr source = std::make_unique<NFileSource>(stream, picture.data.offset, picture.data.size);
    if(picture.isPacked)
    {
        source = NGamePack::OpenZlib(std::move(source));
    }
    QByteArray data = NGamePack::ReadAll(*source, MAX_PICTURE_SIZE);
    if(picture.kind == NPictureKind::BITMAP)
    {
        data = NOfficeArt::MakeBitmap(data);
    }
    else if(picture.kind == NPictureKind::WMF)
    {
        data = NOfficeArt::MakeMetafile(data, picture.width, picture.height);
    }
    else if(picture.kind == NPictureKind::PICT)
    {
        data = QByteArray(PICT_HEADER_SIZE, '\0') + data;
    }
    return data;
}

}

QByteArray NOfficeArt::MakeBitmap(const QByteArray& data)
{
    constexpr quint32 FILE_HEADER_SIZE = 14;
    constexpr quint32 OLD_HEADER_SIZE = 12;
    constexpr quint32 INFO_HEADER_SIZE = 40;
    constexpr quint32 MASKS = 3;
    constexpr quint32 MASKS_WITH_ALPHA = 6;
    constexpr quint32 MAX_PALETTE_BITS = 8;
    NByteParser info(data);
    const quint32 infoSize = info.ReadLe32();
    quint64 pixels = quint64{ FILE_HEADER_SIZE } + infoSize;
    if(infoSize == OLD_HEADER_SIZE)
    {
        info.Seek(10);
        const quint16 bits = info.ReadLe16();
        pixels += bits <= MAX_PALETTE_BITS ? (3U << bits) : 0;
    }
    else
    {
        info.Seek(14);
        const quint16 bits = info.ReadLe16();
        const quint32 compression = info.ReadLe32();
        info.Seek(32);
        const quint32 usedColors = info.ReadLe32();
        const quint64 colors = usedColors == 0 && bits <= MAX_PALETTE_BITS ? 1U << bits : usedColors;
        pixels += colors * sizeof(quint32);
        if(infoSize == INFO_HEADER_SIZE)
        {
            pixels += compression == MASKS ? 12 : compression == MASKS_WITH_ALPHA ? 16
                                                                                  : 0;
        }
    }
    NByteBuilder bitmap;
    bitmap.AddBytes(QByteArrayLiteral("BM"));
    bitmap.AddLe(static_cast<quint32>(FILE_HEADER_SIZE + data.size()));
    bitmap.AddLe(quint32{ 0 });
    bitmap.AddLe(static_cast<quint32>(pixels));
    return ToBytes(bitmap) + data;
}

QByteArray NOfficeArt::MakeMetafile(const QByteArray& data, qint32 width, qint32 height)
{
    constexpr quint32 MAGIC = 0x9AC6CDD7;
    constexpr quint16 UNITS_PER_INCH = 1000;
    constexpr qint64 EMU_PER_INCH = 914400;
    if(data.startsWith(QByteArrayLiteral("\xD7\xCD\xC6\x9A")))
    {
        return data;
    }
    const auto toUnits = [](qint32 size)
    {
        const qint64 units = std::clamp<qint64>(qint64{ size } * UNITS_PER_INCH / EMU_PER_INCH, 1, std::numeric_limits<qint16>::max());
        return static_cast<quint16>(units);
    };
    const std::array<quint16, 10> words{ MAGIC & 0xFFFF, MAGIC >> 16, 0, 0, 0, toUnits(width), toUnits(height), UNITS_PER_INCH, 0, 0 };
    NByteBuilder header;
    quint16 checksum = 0;
    for(const quint16 word : words)
    {
        header.AddLe(word);
        checksum ^= word;
    }
    header.AddLe(checksum);
    return ToBytes(header) + data;
}

void NOfficeArt::AddPictures(NPackedReader& reader, const NFileReaderPtr& stream, const QString& folder, int& number)
{
    for(const NPicture& picture : FindPictures(*stream))
    {
        number++;
        const QString path = folder + QStringLiteral("image-%1.").arg(number) + picture.suffix;
        if(picture.kind == NPictureKind::PLAIN)
        {
            NGamePack::AddStored(reader, stream, path, picture.data);
            continue;
        }
        NGamePack::AddMade(reader, path, NArchiveEntry::UNKNOWN_SIZE, [stream, picture]
                           {
                               const QByteArray data = MakePicture(stream, picture);
                               return data;
                           });
    }
}

}
