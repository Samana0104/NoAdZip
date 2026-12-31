#include "NLossyFormat.h"

#include <QHash>

#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype GUID_SIZE = 16;
constexpr quint64 PART_HEAD_SIZE = 24; // a number of 16 bytes, and the size with this head

// The files of Windows Media
class NAsfParser final
{
public:
    explicit NAsfParser(NSoundTags& tags)
        : tags(&tags)
    {
    }

    [[nodiscard]] static bool IsMatch(const NFileReader& file)
    {
        static const QByteArray START = QByteArray::fromHex("3026b2758e66cf11a6d900aa0062ce6c");
        const bool isMatch = file.Peek(0, static_cast<size_t>(GUID_SIZE)) == START;
        return isMatch;
    }

    // Returns false for a video.
    bool Parse(const NFileReader& file)
    {
        constexpr quint64 COUNT_SIZE = 6;
        NByteParser head(file.ReadBlock(0, PART_HEAD_SIZE));
        head.Skip(GUID_SIZE);
        const quint64 size = head.ReadLe64();
        if(size < PART_HEAD_SIZE + COUNT_SIZE || size > NSoundTags::MAX_SIZE)
        {
            ThrowDamaged();
        }
        ReadParts(file.ReadBlock(PART_HEAD_SIZE + COUNT_SIZE, std::min(size, file.GetSize()) - PART_HEAD_SIZE - COUNT_SIZE));
        return !this->hasVideo;
    }

private:
    enum NValueKind
    {
        TEXT = 0,
        BYTES = 1,
        FLAG = 2,
        NUMBER = 3,
        LONG_NUMBER = 4,
        SHORT_NUMBER = 5
    };

    void ReadParts(const QByteArray& data)
    {
        static const QByteArray STREAM = QByteArray::fromHex("9107dcb7b7a9cf118ee600c00c205365");
        static const QByteArray VIDEO = QByteArray::fromHex("c0ef19bc4d5bcf11a8fd00805f5c442b");
        static const QByteArray TEXTS = QByteArray::fromHex("3326b2758e66cf11a6d900aa0062ce6c");
        static const QByteArray MORE_TEXTS = QByteArray::fromHex("40a4d0d207e3d21197f000a0c95ea850");
        static const QByteArray LONG_TEXTS = QByteArray::fromHex("941c23449894d149a1411d134e457054");
        static const QByteArray EXTENSION = QByteArray::fromHex("b503bf5f2ea9cf118ee300c00c205365");
        constexpr qsizetype EXTENSION_HEAD_SIZE = 22;
        NByteParser parser(data);
        while(parser.GetLeft() >= PART_HEAD_SIZE)
        {
            const QByteArray name = parser.ReadBytes(GUID_SIZE);
            const quint64 size = parser.ReadLe64();
            const QByteArray part = parser.ReadBytes(std::min(size - std::min(size, PART_HEAD_SIZE), parser.GetLeft()));
            if(name == STREAM)
            {
                this->hasVideo = this->hasVideo || part.startsWith(VIDEO);
            }
            else if(name == TEXTS)
            {
                ReadTexts(part);
            }
            else if(name == MORE_TEXTS || name == LONG_TEXTS)
            {
                ReadValues(part, name == LONG_TEXTS);
            }
            else if(name == EXTENSION && !this->isInExtension)
            {
                this->isInExtension = true;
                ReadParts(part.mid(EXTENSION_HEAD_SIZE));
                this->isInExtension = false;
            }
        }
    }

    [[nodiscard]] static QString Decode(const QByteArray& data)
    {
        const QString text = NNameDecoder::DecodeUtf16(data);
        const qsizetype end = text.indexOf(QChar(u'\0'));
        return text.left(end < 0 ? text.size() : end);
    }

    void ReadTexts(const QByteArray& data)
    {
        NByteParser parser(data);
        std::array<quint16, 5> sizes{};
        for(quint16& size : sizes)
        {
            size = parser.ReadLe16();
        }
        size_t index = 0;
        for(const QString& name : { QStringLiteral("TITLE"), QStringLiteral("ARTIST"), QStringLiteral("COPYRIGHT"), QStringLiteral("COMMENT") })
        {
            this->tags->Add(name, Decode(parser.ReadBytes(sizes[index++])));
        }
    }

    void ReadValues(const QByteArray& data, bool isLong)
    {
        constexpr quint64 PLACE_SIZE = 4; // the language and the stream
        NByteParser parser(data);
        for(quint16 left = parser.ReadLe16(); left > 0; left--)
        {
            parser.Skip(isLong ? PLACE_SIZE : 0);
            const quint16 nameSize = parser.ReadLe16();
            QString name = isLong ? QString() : Decode(parser.ReadBytes(nameSize));
            const quint16 kind = parser.ReadLe16();
            const quint32 size = isLong ? parser.ReadLe32() : parser.ReadLe16();
            name = isLong ? Decode(parser.ReadBytes(nameSize)) : name;
            AddValue(name, kind, parser.ReadBytes(size));
        }
    }

    void AddValue(const QString& name, quint16 kind, const QByteArray& data)
    {
        static const QHash<QString, QString> NAMES{ { QStringLiteral("AlbumTitle"), QStringLiteral("ALBUM") }, { QStringLiteral("AlbumArtist"), QStringLiteral("ALBUMARTIST") }, { QStringLiteral("Year"), QStringLiteral("DATE") }, { QStringLiteral("PartOfSet"), QStringLiteral("DISCNUMBER") }, { QStringLiteral("Publisher"), QStringLiteral("ORGANIZATION") }, { QStringLiteral("Writer"), QStringLiteral("LYRICIST") } };
        NByteParser parser(data);
        if(name == QLatin1StringView("WM/Picture") && kind == BYTES)
        {
            const quint8 use = parser.ReadU8();
            const quint32 size = parser.ReadLe32();
            SkipText(parser); // the kind of the file
            SkipText(parser); // a description
            this->tags->AddPicture(parser.ReadBytes(std::min<quint64>(size, parser.GetLeft())), use);
        }
        else if(name == QLatin1StringView("ID3") && kind == BYTES)
        {
            this->tags->ReadId3(data);
        }
        else if(kind == TEXT || kind == NUMBER || kind == LONG_NUMBER || kind == SHORT_NUMBER)
        {
            const QString shorter = name.startsWith(QLatin1StringView("WM/")) ? name.mid(3) : name;
            const QString text = kind == TEXT ? Decode(data) : QString::number(kind == NUMBER ? parser.ReadLe32() : kind == LONG_NUMBER ? parser.ReadLe64()
                                                                                                                                        : parser.ReadLe16());
            this->tags->Add(NAMES.value(shorter, shorter), text);
        }
    }

    static void SkipText(NByteParser& parser)
    {
        quint16 letter = 0;
        do
        {
            letter = parser.ReadLe16();
        } while(letter != 0);
    }

    NSoundTags* tags;
    bool hasVideo = false;
    bool isInExtension = false;
};

// The name of the codec, or an empty text
[[nodiscard]] QString FindCodec(const QByteArray& start)
{
    static const std::array CODECS{ std::pair(QByteArray("MPCK"), QStringLiteral("Musepack")), std::pair(QByteArray("MP+"), QStringLiteral("Musepack")), std::pair(QByteArray("tBaK"), QStringLiteral("TAK")), std::pair(QByteArray("OFR "), QStringLiteral("OptimFROG")) };
    const auto found = std::ranges::find_if(CODECS, [&start](const std::pair<QByteArray, QString>& codec)
                                            {
                                                return start.startsWith(codec.first);
                                            });
    return found == CODECS.end() ? QString() : found->second;
}

// The frames of MP3 and AAC start with ones.
[[nodiscard]] bool IsMpegFrame(const QByteArray& start)
{
    constexpr quint8 TOP_BITS = 0xE0;
    return start.size() >= 2 && static_cast<quint8>(start.at(0)) == 0xFF && (static_cast<quint8>(start.at(1)) & TOP_BITS) == TOP_BITS;
}

}

QStringList NLossyFormat::GetSuffixes() const
{
    return { QStringLiteral("mp3"), QStringLiteral("aac"), QStringLiteral("mpc"), QStringLiteral("wma"), QStringLiteral("tak"), QStringLiteral("ofr") };
}

bool NLossyFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray start = file.Peek(0, static_cast<size_t>(GUID_SIZE));
    bool isMatch = !FindCodec(start).isEmpty();
    NSoundTags tags;
    if(!isMatch && NAsfParser::IsMatch(file))
    {
        isMatch = NAsfParser(tags).Parse(file);
    }
    else if(!isMatch && start.startsWith("ID3"))
    {
        isMatch = tags.ReadStart(file) > 0;
    }
    else if(!isMatch && IsMpegFrame(start))
    {
        isMatch = tags.ReadEnd(file) < file.GetSize();
    }
    return isMatch;
}

NAudioContent NLossyFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr size_t MARK_SIZE = 4;
    NAudioContent content;
    if(NAsfParser::IsMatch(*file))
    {
        content.codec = QStringLiteral("WMA");
        static_cast<void>(NAsfParser(content.tags).Parse(*file));
        return content;
    }
    const quint64 start = content.tags.ReadStart(*file);
    static_cast<void>(content.tags.ReadEnd(*file));
    const QString codec = FindCodec(file->Peek(start, MARK_SIZE));
    content.codec = codec.isEmpty() ? QStringLiteral("MP3") : codec;
    return content;
}

}
