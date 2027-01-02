#include "NOutlookItem.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMailHeader.h"
#include "NMailText.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

NOutlookItem::NOutlookItem(NRead read)
    : read(std::move(read))
{
}

unsigned NOutlookItem::GetCodePage(quint16 number) const
{
    const QByteArray value = this->read(number, NUMBER);
    const unsigned page = value.size() >= 4 ? NByteParser(value).ReadLe32() : 0;
    return page;
}

QDateTime NOutlookItem::ReadTime(quint16 number) const
{
    const QByteArray value = this->read(number, TIME);
    const QDateTime time = value.size() >= 8 ? NTimeDecoder::FromFileTime(NByteParser(value).ReadLe64()) : QDateTime();
    return time;
}

QString NOutlookItem::GetText(quint16 number) const
{
    QString text = NNameDecoder::DecodeUtf16(this->read(number, WIDE_TEXT));
    if(text.isEmpty())
    {
        const QByteArray bytes = this->read(number, BYTE_TEXT);
        const unsigned page = GetCodePage(TEXT_PAGE);
        text = page == 0 ? NNameDecoder::Decode(bytes) : NDocumentFiles::DecodePage(bytes, page);
    }
    // In data files, a subject can start with a mark and the length of its "Re: ".
    constexpr QChar MARK(u'\1');
    constexpr qsizetype MARK_SIZE = 2;
    text = number == SUBJECT && text.startsWith(MARK) ? text.mid(MARK_SIZE) : text;
    const qsizetype end = text.indexOf(QChar(u'\0'));
    return end < 0 ? text : text.left(end);
}

QString NOutlookItem::GetFileName() const
{
    QString name;
    for(const quint16 number : { LONG_NAME, SHORT_NAME, DISPLAY_NAME })
    {
        name = name.isEmpty() ? GetText(number).section(QLatin1Char('\\'), -1).section(QLatin1Char('/'), -1).trimmed() : name;
    }
    return name;
}

QDateTime NOutlookItem::GetTime() const
{
    const QDateTime sent = ReadTime(SENT_TIME);
    const QDateTime time = sent.isValid() ? sent : ReadTime(RECEIVED_TIME);
    return time;
}

QString NOutlookItem::GetHeaders() const
{
    const QString headers = GetText(HEADERS);
    QString lines;
    if(!headers.trimmed().isEmpty())
    {
        lines = NMailHeader(headers.toUtf8()).ToText();
    }
    else
    {
        const QString address = GetText(SENDER_ADDRESS);
        const QString sender = GetText(SENDER_NAME) + (address.isEmpty() ? QString() : QStringLiteral(" <%1>").arg(address));
        const std::array<std::pair<QString, QString>, 5> values{ { { QStringLiteral("From"), sender }, { QStringLiteral("To"), GetText(SENT_TO) }, { QStringLiteral("Cc"), GetText(COPY_TO) }, { QStringLiteral("Subject"), GetText(SUBJECT) }, { QStringLiteral("Date"), GetTime().toString(Qt::RFC2822Date) } } };
        for(const auto& [name, value] : values)
        {
            lines += value.trimmed().isEmpty() ? QString() : name + QStringLiteral(": ") + value.simplified() + QLatin1Char('\n');
        }
    }
    return lines;
}

QString NOutlookItem::GetPage() const
{
    constexpr unsigned UTF8_PAGE = 65001;
    const QByteArray bytes = this->read(HTML, BINARY);
    const unsigned codePage = GetCodePage(HTML_PAGE);
    QString text;
    if(bytes.isEmpty())
    {
        text = GetText(HTML);
    }
    else if(codePage == UTF8_PAGE)
    {
        text = QString::fromUtf8(bytes);
    }
    else
    {
        text = codePage == 0 ? NNameDecoder::Decode(bytes) : NDocumentFiles::DecodePage(bytes, codePage);
    }
    return text;
}

QByteArray NOutlookItem::GetRtf() const
{
    const QByteArray rtf = UnpackRtf(this->read(PACKED_RTF, BINARY));
    return rtf;
}

void NOutlookItem::AddTexts(NPackedReader& reader, const QString& folder) const
{
    NDocumentFiles::AddText(reader, folder + QStringLiteral("headers.txt"), GetHeaders());
    NDocumentFiles::AddText(reader, folder + QStringLiteral("message.txt"), GetText(TEXT));
    NDocumentFiles::AddText(reader, folder + QStringLiteral("message.html"), GetPage());
    const QByteArray rtf = GetRtf();
    if(!rtf.isEmpty())
    {
        NGamePack::AddText(reader, folder + QStringLiteral("message.rtf"), rtf);
    }
}

// A simple LZ77 whose window starts with text that most RTF files contain
QByteArray NOutlookItem::UnpackRtf(const QByteArray& packed)
{
    constexpr quint32 PACKED = 0x75465A4C; // LZFu
    constexpr quint32 STORED = 0x414C454D; // MELA
    constexpr size_t WINDOW_SIZE = 4096;
    constexpr quint64 HEAD_SIZE = 16;
    constexpr quint32 MAX_SIZE = 256 * 1024 * 1024;
    constexpr int FLAG_COUNT = 8;
    constexpr quint32 MIN_MATCH = 2;
    const QByteArray start = QByteArrayLiteral("{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss \\fmodern \\fscript \\fdecor MS Sans SerifSymbolArialTimes New RomanCourier{\\colortbl\\red0\\green0\\blue0\r\n\\par \\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx");
    QByteArray result;
    if(static_cast<quint64>(packed.size()) < HEAD_SIZE)
    {
        return result;
    }
    NByteParser parser(packed);
    parser.Skip(sizeof(quint32));
    const quint32 size = parser.ReadLe32();
    const quint32 kind = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // checksum
    if(kind == STORED)
    {
        result = parser.ReadBytes(std::min<quint64>(size, parser.GetLeft()));
    }
    else if(kind == PACKED && size <= MAX_SIZE)
    {
        std::array<char, WINDOW_SIZE> window{};
        std::ranges::copy(start, window.begin());
        size_t position = static_cast<size_t>(start.size());
        const auto put = [&window, &position, &result](char letter)
        {
            window[position] = letter;
            position = (position + 1) % WINDOW_SIZE;
            result += letter;
        };
        bool isFinished = false;
        while(!isFinished && parser.GetLeft() > 0)
        {
            const quint8 flags = parser.ReadU8();
            for(int bit = 0; bit < FLAG_COUNT && !isFinished && parser.GetLeft() > 0; bit++)
            {
                if((flags >> bit & 1) == 0)
                {
                    put(static_cast<char>(parser.ReadU8()));
                    continue;
                }
                if(parser.GetLeft() < sizeof(quint16))
                {
                    isFinished = true;
                    continue;
                }
                const quint16 match = parser.ReadBe16();
                const size_t from = match >> 4;
                const quint32 length = (match & 0x0F) + MIN_MATCH;
                isFinished = from == position; // the end
                for(quint32 index = 0; index < length && !isFinished; index++)
                {
                    put(window[(from + index) % WINDOW_SIZE]);
                }
            }
            isFinished = isFinished || result.size() > static_cast<qsizetype>(MAX_SIZE);
        }
        result = result.left(size);
    }
    return result;
}

}
