#include "NRtfWriter.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT_TEXT{ "text" };
constexpr QLatin1StringView SLOT_PICTURES{ "pictures" };

struct NPictureInfo
{
    bool isPng = false;
    quint32 width = 0;
    quint32 height = 0;
};

QByteArray EncodeText(const QString& text)
{
    QByteArray bytes;
    for(const QChar letter : text)
    {
        const char16_t code = letter.unicode();
        if(code == u'\n')
        {
            bytes += "\\par\r\n";
        }
        else if(code == u'\t')
        {
            bytes += "\\tab ";
        }
        else if(code == u'\\' || code == u'{' || code == u'}')
        {
            bytes += '\\';
            bytes += static_cast<char>(code);
        }
        else if(code >= 0x20 && code < 0x7F)
        {
            bytes += static_cast<char>(code);
        }
        else if(code >= 0x80)
        {
            bytes += "\\u" + QByteArray::number(static_cast<qint16>(code)) + '?'; // the question mark is for programs without Unicode
        }
    }
    return bytes;
}

// Goes through the segments to the one with the size.
NPictureInfo ReadJpeg(const QByteArray& data)
{
    constexpr quint8 FIRST_FRAME = 0xC0;
    constexpr quint8 LAST_FRAME = 0xCF;
    constexpr std::array<quint8, 3> OTHERS{ 0xC4, 0xC8, 0xCC }; // tables between the kinds of frames
    NByteParser parser(data);
    parser.Skip(sizeof(quint16));
    NPictureInfo info;
    while(info.width == 0)
    {
        const quint16 marker = parser.ReadBe16();
        const quint8 kind = static_cast<quint8>(marker);
        const quint16 size = parser.ReadBe16();
        if((marker >> 8) != 0xFF || size < sizeof(quint16))
        {
            ThrowDamaged();
        }
        if(kind >= FIRST_FRAME && kind <= LAST_FRAME && std::ranges::find(OTHERS, kind) == OTHERS.end())
        {
            parser.Skip(1); // bits
            info.height = parser.ReadBe16();
            info.width = std::max<quint32>(parser.ReadBe16(), 1);
        }
        else
        {
            parser.Skip(size - sizeof(quint16));
        }
    }
    return info;
}

NPictureInfo ReadInfo(const QByteArray& data, const QString& name)
{
    constexpr quint64 PNG_SIZE_POS = 16;
    constexpr quint32 MAX_SIDE = 32767; // of a number in RTF
    NPictureInfo info;
    if(data.startsWith("\x89PNG"))
    {
        NByteParser parser(data);
        parser.Skip(PNG_SIZE_POS);
        info.isPng = true;
        info.width = parser.ReadBe32();
        info.height = parser.ReadBe32();
    }
    else if(data.startsWith("\xFF\xD8"))
    {
        info = ReadJpeg(data);
    }
    else
    {
        ThrowUnsupported(name);
    }
    if(info.width > MAX_SIDE || info.height > MAX_SIDE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return info;
}

QByteArray EncodePicture(const QByteArray& data, const QString& name)
{
    constexpr quint32 TWIPS_PER_PIXEL = 15; // at 96 dots per inch
    constexpr quint32 MAX_WIDTH = 9000;     // of the text on a page
    constexpr qsizetype LINE_SIZE = 64;     // bytes
    const NPictureInfo info = ReadInfo(data, name);
    const quint32 width = std::clamp<quint32>(info.width * TWIPS_PER_PIXEL, 1, MAX_WIDTH);
    const quint32 height = static_cast<quint32>(quint64{ info.height } * width / std::max<quint32>(info.width, 1));
    QByteArray bytes = "{\\pict" + QByteArray(info.isPng ? "\\pngblip" : "\\jpegblip") + "\\picw" + QByteArray::number(info.width) + "\\pich" + QByteArray::number(info.height) + "\\picwgoal" + QByteArray::number(width) + "\\pichgoal" + QByteArray::number(height) + "\r\n";
    for(qsizetype pos = 0; pos < data.size(); pos += LINE_SIZE)
    {
        bytes += data.mid(pos, LINE_SIZE).toHex() + "\r\n";
    }
    return bytes + "}\\par\r\n";
}

}

QStringList NRtfWriter::GetSuffixes() const
{
    return { QStringLiteral("rtf") };
}

QList<NPackSlot> NRtfWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { .key = SLOT_TEXT, .patterns = { QStringLiteral("*.txt") }, .isRequired = true, .choices = {}, .value = {} },
             { .key = SLOT_PICTURES, .patterns = { QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg") }, .choices = {}, .value = {} } };
}

void NRtfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(QByteArrayLiteral("{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl{\\f0\\fnil Arial;}}\r\n\\uc1\\pard\\f0\\fs22\r\n"));
    const QList<NPackItem> texts = job.GetFiles(SLOT_TEXT);
    for(const NPackItem& item : texts)
    {
        const QString text = NNameDecoder::Decode(input.Read(item)).remove(QChar::ByteOrderMark).remove(QLatin1Char('\r'));
        out.Write(EncodeText(text.endsWith(QLatin1Char('\n')) ? text : text + QLatin1Char('\n')));
    }
    const QList<NPackItem> pictures = job.GetFiles(SLOT_PICTURES);
    for(const NPackItem& item : pictures)
    {
        out.Write(EncodePicture(input.Read(item), item.path));
    }
    out.Write(QByteArrayLiteral("}\r\n"));
}

}
