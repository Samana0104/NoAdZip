#include "NFlashFormat.h"

#include <QHash>

#include "NFileSource.h"
#include "NFlashStepDecoder.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NPngImage.h"
#include "NProgramFile.h"
#include "NSoundFiles.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 8;
constexpr quint32 MAX_SIZE = 1024U * 1024 * 1024;
constexpr quint8 MAX_VERSION = 80;

enum class NTag : quint16
{
    END = 0,
    JPEG = 6, // without the tables, which are in a tag of their own
    JPEG_TABLES = 8,
    SOUND = 14,
    SOUND_HEAD = 18,
    SOUND_BLOCK = 19,
    PIXELS = 20,
    JPEG_2 = 21,
    JPEG_3 = 35,
    PIXELS_2 = 36,
    SPRITE = 39,
    SOUND_HEAD_2 = 45,
    EXPORTS = 56,
    OLD_CODE = 72,
    SYMBOLS = 76,
    METADATA = 77,
    CODE = 82,
    DATA = 87,
    JPEG_4 = 90,
    FONT = 91
};

enum class NSoundKind : quint8
{
    PLAIN = 0,
    STEPS = 1,
    MP3 = 2,
    PLAIN_LITTLE = 3
};

struct NSoundHead
{
    NSoundKind kind = NSoundKind::PLAIN;
    NSoundFormat format;
};

NSoundHead ReadSoundHead(quint8 flags)
{
    constexpr quint32 TOP_RATE = 44100;
    constexpr unsigned KIND_SHIFT = 4;
    constexpr unsigned RATE_SHIFT = 2;
    constexpr quint8 RATE_MASK = 3;
    constexpr quint8 WIDE_FLAG = 2;
    constexpr quint8 STEREO_FLAG = 1;
    NSoundHead head;
    head.kind = static_cast<NSoundKind>(flags >> KIND_SHIFT);
    head.format.rate = TOP_RATE >> (RATE_MASK - (flags >> RATE_SHIFT & RATE_MASK));
    head.format.bits = (flags & WIDE_FLAG) != 0 || head.kind == NSoundKind::STEPS ? 16 : 8;
    head.format.channels = (flags & STEREO_FLAG) != 0 ? 2 : 1;
    return head;
}

// The picture of a tag with pixels, which are packed with zlib
QByteArray MakePicture(const QByteArray& tag, bool hasAlpha)
{
    enum class NPixelKind : quint8
    {
        PALETTE = 3,
        WORDS = 4,
        COLOR = 5
    };
    constexpr quint64 MAX_PIXELS = 256ULL * 1024 * 1024;
    constexpr size_t ROW_ALIGNMENT = 4;
    constexpr quint8 FULL = 255;
    constexpr int WORD_COLOR = 31; // the highest value of a color with 5 bits
    NByteParser parser(tag);
    parser.Skip(sizeof(quint16)); // number of the picture
    const NPixelKind kind = static_cast<NPixelKind>(parser.ReadU8());
    const quint32 width = parser.ReadLe16();
    const quint32 height = parser.ReadLe16();
    const size_t colorCount = kind == NPixelKind::PALETTE ? size_t{ parser.ReadU8() } + 1 : 0;
    const bool isKnown = kind == NPixelKind::PALETTE || kind == NPixelKind::WORDS || kind == NPixelKind::COLOR;
    if(!isKnown || width == 0 || height == 0 || quint64{ width } * height > MAX_PIXELS)
    {
        ThrowDamaged();
    }
    const size_t colorSize = hasAlpha ? 4 : 3;
    const size_t pixelSize = kind == NPixelKind::PALETTE ? 1 : kind == NPixelKind::WORDS ? 2
                                                                                         : 4;
    const size_t rowSize = (width * pixelSize + ROW_ALIGNMENT - 1) / ROW_ALIGNMENT * ROW_ALIGNMENT;
    const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(parser.ReadBytes(parser.GetLeft())));
    std::vector<quint8> palette(colorCount * colorSize);
    source->ReadExact(palette.data(), palette.size());
    std::vector<quint8> pixels;
    std::vector<quint8> row(rowSize);
    for(quint32 line = 0; line < height; line++)
    {
        source->ReadExact(row.data(), row.size());
        for(size_t column = 0; column < width; column++)
        {
            std::array<quint8, NPngImage::PIXEL_SIZE> pixel{ 0, 0, 0, FULL };
            const quint8* const place = row.data() + column * pixelSize;
            if(kind == NPixelKind::PALETTE)
            {
                const size_t color = place[0];
                if(color < colorCount)
                {
                    std::copy_n(palette.begin() + static_cast<ptrdiff_t>(color * colorSize), colorSize, pixel.begin());
                }
            }
            else if(kind == NPixelKind::WORDS)
            {
                const int word = place[0] << 8 | place[1];
                pixel = { static_cast<quint8>((word >> 10 & WORD_COLOR) * FULL / WORD_COLOR), static_cast<quint8>((word >> 5 & WORD_COLOR) * FULL / WORD_COLOR), static_cast<quint8>((word & WORD_COLOR) * FULL / WORD_COLOR), FULL };
            }
            else
            {
                pixel = { place[1], place[2], place[3], hasAlpha ? place[0] : FULL };
            }
            if(hasAlpha && pixel[3] != FULL && pixel[3] != 0)
            {
                // The colors were multiplied with the alpha value.
                for(size_t color = 0; color < 3; color++)
                {
                    pixel[color] = static_cast<quint8>(std::min<int>(pixel[color] * FULL / pixel[3], FULL));
                }
            }
            pixels.insert(pixels.end(), pixel.begin(), pixel.end());
        }
    }
    const QByteArray png = NPngImage::Make(width, height, pixels);
    return png;
}

// Old programs wrote an end and a start in front of the picture, or between the tables and the picture.
QByteArray CleanJpeg(QByteArray data)
{
    const QByteArray seam = QByteArray::fromHex("FFD9FFD8");
    data = data.startsWith(seam) ? data.sliced(seam.size()) : data;
    const qsizetype found = data.indexOf(seam);
    return found > 0 ? data.remove(found, seam.size()) : data;
}

class NFlashReader final
{
public:
    explicit NFlashReader(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Open()
    {
        const QByteArray movie = Unpack();
        NByteParser parser(movie);
        parser.Skip(HEAD_SIZE);
        constexpr unsigned SIZE_BITS = 5;
        constexpr unsigned SIZE_SHIFT = 3;
        constexpr unsigned SIDES = 4;
        constexpr unsigned BYTE_BITS = 8;
        const unsigned sideBits = parser.ReadU8() >> SIZE_SHIFT;
        parser.Skip((SIZE_BITS + sideBits * SIDES + BYTE_BITS - 1) / BYTE_BITS - 1); // the rest of the size
        parser.Skip(2 * sizeof(quint16));                                            // speed, number of frames
        try
        {
            FindNames(movie, parser.GetPos());
            ReadTags(parser, QStringLiteral("sounds/stream"), 0);
        }
        catch(const NArchiveError& error)
        {
            this->reader->SetListError(error);
        }
        NGamePack::AddText(*this->reader, QStringLiteral("unpacked.swf"), "FWS" + movie.mid(3));
        return std::move(this->reader);
    }

private:
    struct NTagHead
    {
        NTag tag = NTag::END;
        quint64 size = 0;
    };

    [[nodiscard]] static NTagHead ReadTag(NByteParser& parser)
    {
        constexpr unsigned SIZE_BITS = 6;
        constexpr quint16 LONG_SIZE = (1 << SIZE_BITS) - 1;
        const quint16 head = parser.ReadLe16();
        NTagHead result;
        result.tag = static_cast<NTag>(head >> SIZE_BITS);
        result.size = head & LONG_SIZE;
        result.size = result.size == LONG_SIZE ? parser.ReadLe32() : result.size;
        return result;
    }

    // Everything behind the first 8 bytes can be packed.
    [[nodiscard]] QByteArray Unpack() const
    {
        constexpr quint64 LZMA_SETTINGS = 5;
        QByteArray movie = this->file->ReadBlock(0, HEAD_SIZE);
        const char kind = movie[0];
        NByteParser head(movie);
        head.Skip(sizeof(quint32));
        const quint32 size = head.ReadLe32();
        NSourcePtr source;
        if(kind == 'Z')
        {
            const quint64 dataPos = HEAD_SIZE + sizeof(quint32) + LZMA_SETTINGS;
            NByteParser settings(this->file->ReadBlock(HEAD_SIZE + sizeof(quint32), LZMA_SETTINGS));
            const NLzmaProps props = NLzmaProps::FromByte(settings.ReadU8());
            const quint32 dictionary = settings.ReadLe32();
            const auto open = [&](std::optional<quint64> dataSize)
            {
                NSourcePtr data = std::make_unique<NFileSource>(this->file, dataPos, this->file->GetSize() - dataPos);
                return std::make_unique<NLzmaDecoder>(MakeInput(std::move(data)), props, dictionary, dataSize);
            };
            try
            {
                // Players trust the end marker more than the size.
                const NSourcePtr marked = open(std::nullopt);
                movie += NGamePack::ReadAll(*marked, MAX_SIZE);
                return movie;
            }
            catch(const NArchiveError&)
            {
                if(size < HEAD_SIZE || size > MAX_SIZE)
                {
                    throw;
                }
                source = open(size - HEAD_SIZE);
            }
        }
        else
        {
            source = std::make_unique<NFileSource>(this->file, HEAD_SIZE, this->file->GetSize() - HEAD_SIZE);
            source = kind == 'C' ? NGamePack::OpenZlib(std::move(source)) : std::move(source);
        }
        movie += NGamePack::ReadAll(*source, MAX_SIZE);
        return movie;
    }

    // Some tags give names to the numbers of others, and come after them.
    void FindNames(const QByteArray& movie, quint64 start)
    {
        NByteParser parser(movie);
        parser.Seek(start);
        NTagHead head = ReadTag(parser);
        while(head.tag != NTag::END)
        {
            NByteParser tag(parser.ReadBytes(std::min(head.size, parser.GetLeft())));
            if(head.tag == NTag::EXPORTS || head.tag == NTag::SYMBOLS)
            {
                const quint16 count = tag.ReadLe16();
                for(quint16 index = 0; index < count; index++)
                {
                    const quint16 id = tag.ReadLe16();
                    this->names.insert(id, NNameDecoder::Decode(tag.ReadCString()));
                }
            }
            head = parser.GetLeft() < sizeof(quint16) ? NTagHead() : ReadTag(parser);
        }
    }

    [[nodiscard]] QString MakePath(const QString& folder, quint16 id, const QString& suffix)
    {
        const QString name = this->names.value(id);
        const QString path = this->paths.Make(NGamePack::CleanPath(folder + QStringLiteral("/%1").arg(id) + (name.isEmpty() ? QString() : QLatin1Char('-') + NProgramFile::CleanName(name)) + QLatin1Char('.') + suffix));
        return path;
    }

    // stream: the name for the sound that runs with the frames
    void ReadTags(NByteParser& parser, const QString& stream, int depth)
    {
        constexpr int MAX_DEPTH = 8;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        std::optional<NSoundHead> streamHead;
        QByteArray streamData;
        NTagHead head = parser.GetLeft() < sizeof(quint16) ? NTagHead() : ReadTag(parser);
        while(head.tag != NTag::END)
        {
            const QByteArray tag = parser.ReadBytes(std::min(head.size, parser.GetLeft()));
            NByteParser data(tag);
            if(head.tag == NTag::SPRITE)
            {
                const quint16 id = data.ReadLe16();
                data.Skip(sizeof(quint16)); // number of frames
                ReadTags(data, QStringLiteral("sounds/%1-stream").arg(id), depth + 1);
            }
            else if(head.tag == NTag::SOUND_HEAD || head.tag == NTag::SOUND_HEAD_2)
            {
                data.Skip(1); // how to play it
                streamHead = ReadSoundHead(data.ReadU8());
            }
            else if(head.tag == NTag::SOUND_BLOCK && streamHead)
            {
                constexpr qsizetype MP3_HEAD = 4; // number of samples, how many to skip
                streamData += streamHead->kind == NSoundKind::MP3 ? tag.mid(MP3_HEAD) : tag;
            }
            else
            {
                AddTag(head.tag, tag);
            }
            head = parser.GetLeft() < sizeof(quint16) ? NTagHead() : ReadTag(parser);
        }
        if(streamHead && !streamData.isEmpty())
        {
            AddSound(stream, *streamHead, streamData, std::nullopt);
        }
    }

    void AddJpeg(quint16 id, const QByteArray& data)
    {
        const QString suffix = NProgramFile::GuessSuffix(data.left(16));
        NGamePack::AddText(*this->reader, MakePath(QStringLiteral("images"), id, suffix == QStringLiteral("bin") ? QStringLiteral("jpg") : suffix), suffix == QStringLiteral("png") || suffix == QStringLiteral("gif") ? data : CleanJpeg(data));
    }

    void AddTag(NTag tag, const QByteArray& bytes)
    {
        NByteParser data(bytes);
        switch(tag)
        {
        case NTag::JPEG_TABLES:
        {
            this->tables = bytes;
            break;
        }
        case NTag::JPEG:
        {
            const quint16 id = data.ReadLe16();
            AddJpeg(id, this->tables + bytes.mid(sizeof(quint16)));
            break;
        }
        case NTag::JPEG_2:
        {
            const quint16 id = data.ReadLe16();
            AddJpeg(id, bytes.mid(sizeof(quint16)));
            break;
        }
        case NTag::JPEG_3:
        case NTag::JPEG_4:
        {
            const quint16 id = data.ReadLe16();
            const quint32 size = data.ReadLe32();
            data.Skip(tag == NTag::JPEG_4 ? sizeof(quint16) : 0);
            AddJpeg(id, data.ReadBytes(std::min<quint64>(size, data.GetLeft())));
            break;
        }
        case NTag::PIXELS:
        case NTag::PIXELS_2:
        {
            const quint16 id = data.ReadLe16();
            const bool hasAlpha = tag == NTag::PIXELS_2;
            NGamePack::AddMade(*this->reader, MakePath(QStringLiteral("images"), id, QStringLiteral("png")), NArchiveEntry::UNKNOWN_SIZE, [bytes, hasAlpha]
                               {
                                   const QByteArray png = MakePicture(bytes, hasAlpha);
                                   return png;
                               });
            break;
        }
        case NTag::SOUND:
        {
            const quint16 id = data.ReadLe16();
            const NSoundHead head = ReadSoundHead(data.ReadU8());
            const quint32 count = data.ReadLe32();
            data.Skip(head.kind == NSoundKind::MP3 ? sizeof(quint16) : 0); // how many samples to skip
            const QString name = this->names.value(id);
            AddSound(QStringLiteral("sounds/%1").arg(id) + (name.isEmpty() ? QString() : QLatin1Char('-') + NProgramFile::CleanName(name)), head, data.ReadBytes(data.GetLeft()), count);
            break;
        }
        case NTag::DATA:
        {
            const quint16 id = data.ReadLe16();
            data.Skip(sizeof(quint32));
            const QByteArray content = data.ReadBytes(data.GetLeft());
            NGamePack::AddText(*this->reader, MakePath(QStringLiteral("data"), id, NProgramFile::GuessSuffix(content.left(16))), content);
            break;
        }
        case NTag::FONT:
        {
            const quint16 id = data.ReadLe16();
            data.Skip(1); // style
            const QString name = NNameDecoder::Decode(data.ReadCString());
            this->names.insert(id, name);
            const QByteArray font = data.ReadBytes(data.GetLeft());
            if(!font.isEmpty())
            {
                NGamePack::AddText(*this->reader, MakePath(QStringLiteral("fonts"), id, QStringLiteral("otf")), font);
            }
            break;
        }
        case NTag::METADATA:
        {
            NGamePack::AddText(*this->reader, this->paths.Make(QStringLiteral("metadata.xml")), data.ReadCString());
            break;
        }
        case NTag::CODE:
        case NTag::OLD_CODE:
        {
            QString name;
            if(tag == NTag::CODE)
            {
                data.Skip(sizeof(quint32)); // when it starts
                name = NProgramFile::CleanName(NNameDecoder::Decode(data.ReadCString()));
            }
            NGamePack::AddText(*this->reader, this->paths.Make(NGamePack::CleanPath(QStringLiteral("code/") + (name.isEmpty() ? QStringLiteral("code") : name) + QStringLiteral(".abc"))), data.ReadBytes(data.GetLeft()));
            break;
        }
        default:
        {
            break; // shapes, texts, and where they are. They are in unpacked.swf.
        }
        }
    }

    void AddSound(const QString& name, const NSoundHead& head, const QByteArray& data, std::optional<quint32> count)
    {
        if(head.kind == NSoundKind::MP3)
        {
            NGamePack::AddText(*this->reader, this->paths.Make(NGamePack::CleanPath(name + QStringLiteral(".mp3"))), data);
        }
        else if(head.kind == NSoundKind::PLAIN || head.kind == NSoundKind::PLAIN_LITTLE)
        {
            const quint64 size = static_cast<quint64>(data.size()) / head.format.GetFrameSize() * head.format.GetFrameSize();
            NGamePack::AddText(*this->reader, this->paths.Make(NGamePack::CleanPath(name + QStringLiteral(".wav"))), NSoundFiles::MakeWavHead(head.format, size) + data.left(static_cast<qsizetype>(size)));
        }
        else if(head.kind == NSoundKind::STEPS && count && *count <= static_cast<quint64>(data.size()) * 4)
        {
            NGamePack::AddMade(*this->reader, this->paths.Make(NGamePack::CleanPath(name + QStringLiteral(".wav"))), NArchiveEntry::UNKNOWN_SIZE, [data, format = head.format, count = *count]
                               {
                                   const NSampleSource::NSamples samples = NFlashStepDecoder::Unpack(data, format.channels, count);
                                   std::vector<quint8> bytes;
                                   NSampleSource::Store(samples, format, bytes);
                                   return NSoundFiles::MakeWavHead(format, bytes.size()) + QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
                               });
        }
        else
        {
            NGamePack::AddText(*this->reader, this->paths.Make(NGamePack::CleanPath(name + QStringLiteral(".sound"))), data); // voices in formats that nothing else uses
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NUniquePaths paths;
    QHash<quint16, QString> names;
    QByteArray tables;
};

}

QStringList NFlashFormat::GetSuffixes() const
{
    return { QStringLiteral("swf") };
}

bool NFlashFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    bool isMatch = head.size() == static_cast<qsizetype>(HEAD_SIZE) && (head.startsWith("FWS") || head.startsWith("CWS") || head.startsWith("ZWS"));
    if(isMatch)
    {
        NByteParser parser(head);
        parser.Skip(3);
        const quint8 version = parser.ReadU8();
        const quint32 size = parser.ReadLe32();
        const bool hasMarker = head[0] == 'Z'; // the size can be wrong
        isMatch = version > 0 && version <= MAX_VERSION && (hasMarker || (size > HEAD_SIZE && size <= MAX_SIZE));
    }
    return isMatch;
}

NArchiveReaderPtr NFlashFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NFlashReader(file).Open();
    return reader;
}

}
