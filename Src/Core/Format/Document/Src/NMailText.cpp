#include "NMailText.h"

#include <QRegularExpression>

#include "NDocumentFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned UTF8_PAGE = 65001;
constexpr unsigned JIS_PAGE = 50220;

// Returns 0 for names that are not known.
unsigned GetPage(const QByteArray& charset)
{
    struct NName
    {
        QByteArrayView name;
        unsigned page;
    };
    static constexpr std::array NAMES{
        NName{ "utf-8", UTF8_PAGE }, NName{ "utf8", UTF8_PAGE }, NName{ "us-ascii", NNameDecoder::WESTERN }, NName{ "ascii", NNameDecoder::WESTERN },
        NName{ "euc-kr", 949 }, NName{ "ks_c_5601-1987", 949 }, NName{ "ks_c_5601", 949 }, NName{ "cp949", 949 }, NName{ "uhc", 949 }, NName{ "johab", 1361 },
        NName{ "iso-2022-jp", JIS_PAGE }, NName{ "shift_jis", 932 }, NName{ "x-sjis", 932 }, NName{ "sjis", 932 }, NName{ "euc-jp", 20932 },
        NName{ "gb2312", 936 }, NName{ "gbk", 936 }, NName{ "gb18030", 54936 }, NName{ "big5", 950 }, NName{ "koi8-r", 20866 }, NName{ "koi8-u", 21866 },
        NName{ "iso-8859-1", NNameDecoder::WESTERN }, NName{ "iso-8859-2", 28592 }, NName{ "iso-8859-5", 28595 }, NName{ "iso-8859-7", 28597 }, NName{ "iso-8859-9", 1254 }, NName{ "iso-8859-15", 28605 }
    };
    const QByteArray name = charset.trimmed().toLower();
    const auto found = std::ranges::find(NAMES, name, [](const NName& item)
                                         {
                                             return item.name.toByteArray();
                                         });
    unsigned page = found == NAMES.end() ? 0 : found->page;
    for(const QByteArrayView prefix : { QByteArrayView("windows-"), QByteArrayView("cp") })
    {
        page = page == 0 && name.startsWith(prefix) ? name.mid(prefix.size()).toUInt() : page;
    }
    return page;
}

}

// Japanese mails switch to letters of two bytes with "ESC $ B", and back with "ESC ( B".
QByteArray NMailText::JisToShiftJis(const QByteArray& bytes)
{
    constexpr char ESCAPE = 0x1B;
    constexpr quint8 FIRST = 0x21;
    constexpr quint8 LAST = 0x7E;
    constexpr qsizetype ESCAPE_SIZE = 3;
    QByteArray result;
    bool isDouble = false;
    for(qsizetype index = 0; index < bytes.size(); index++)
    {
        if(bytes.at(index) == ESCAPE && index + ESCAPE_SIZE <= bytes.size())
        {
            isDouble = bytes.at(index + 1) == '$';
            index += ESCAPE_SIZE - 1;
            continue;
        }
        const quint8 row = static_cast<quint8>(bytes.at(index));
        const quint8 cell = index + 1 < bytes.size() ? static_cast<quint8>(bytes.at(index + 1)) : 0;
        if(!isDouble || row < FIRST || row > LAST || cell < FIRST || cell > LAST)
        {
            result += bytes.at(index);
            continue;
        }
        const int lead = (row - FIRST) / 2 + (row < 0x5F ? 0x81 : 0xC1);
        const int oddTrail = cell + (cell < 0x60 ? 0x1F : 0x20);
        result += static_cast<char>(lead);
        result += static_cast<char>(row % 2 != 0 ? oddTrail : cell + 0x7E);
        index++;
    }
    return result;
}

QString NMailText::Decode(const QByteArray& bytes, const QByteArray& charset)
{
    const unsigned page = GetPage(charset);
    QString text;
    if(page == UTF8_PAGE)
    {
        text = QString::fromUtf8(bytes);
    }
    else if(page == JIS_PAGE)
    {
        text = NDocumentFiles::DecodePage(JisToShiftJis(bytes), NNameDecoder::JAPANESE);
    }
    else if(page == 0 || page == NNameDecoder::WESTERN)
    {
        // Many programs write Latin-1 or ASCII for anything.
        text = NNameDecoder::Decode(bytes);
    }
    else
    {
        text = NDocumentFiles::DecodePage(bytes, page);
    }
    return text;
}

QByteArray NMailText::DecodeQuoted(const QByteArray& data, char mark)
{
    QByteArray result;
    result.reserve(data.size());
    for(qsizetype index = 0; index < data.size(); index++)
    {
        if(data.at(index) != mark)
        {
            result += data.at(index);
            continue;
        }
        const QByteArray digits = data.mid(index + 1, 2);
        bool isNumber = false;
        const int value = digits.toInt(&isNumber, 16);
        if(isNumber && digits.size() == 2)
        {
            result += static_cast<char>(value);
            index += 2;
        }
        else if(mark == '=' && (digits.startsWith('\n') || digits == "\r\n"))
        {
            index += digits.startsWith('\n') ? 1 : 2; // the line goes on
        }
        else
        {
            result += mark;
        }
    }
    return result;
}

QString NMailText::DecodeHeader(const QByteArray& line)
{
    static const QRegularExpression PATTERN(QStringLiteral("=\\?([^?*\\s]+)(?:\\*[^?]*)?\\?([bBqQ])\\?([^?\\s]*)\\?="));
    const QString source = QString::fromLatin1(line);
    QString text;
    QByteArray bytes; // Letters can be split between two parts, so parts in the same charset are decoded together.
    QByteArray charset;
    qsizetype position = 0;
    const auto finish = [&text, &bytes, &charset]
    {
        text += bytes.isEmpty() ? QString() : Decode(bytes, charset);
        bytes.clear();
    };
    for(const QRegularExpressionMatch& match : PATTERN.globalMatch(source))
    {
        const QByteArray between = line.mid(position, match.capturedStart() - position);
        const QByteArray nextCharset = match.captured(1).toLatin1().toLower();
        const bool isNext = position > 0 && between.trimmed().isEmpty(); // spaces between two parts do not count
        if(!isNext || nextCharset != charset)
        {
            finish();
        }
        text += isNext ? QString() : Decode(between, {});
        charset = nextCharset;
        const QByteArray data = match.captured(3).toLatin1();
        const bool isBase64 = match.captured(2).toLower() == QLatin1StringView("b");
        bytes += isBase64 ? QByteArray::fromBase64(data) : DecodeQuoted(QByteArray(data).replace('_', ' '), '=');
        position = match.capturedEnd();
    }
    finish();
    text += Decode(line.mid(position), {});
    return text;
}

QByteArray NMailText::EncodeHeader(const QString& text)
{
    constexpr qsizetype LETTERS = 15; // in one part. A line should not be longer than 76 bytes.
    const bool isPlain = std::ranges::all_of(text, [](QChar letter)
                                             {
                                                 return letter >= QLatin1Char(' ') && letter <= QLatin1Char('~');
                                             });
    QByteArray result;
    if(isPlain)
    {
        result = text.toLatin1();
    }
    else
    {
        qsizetype position = 0;
        while(position < text.size())
        {
            qsizetype count = std::min(LETTERS, text.size() - position);
            count += position + count < text.size() && text.at(position + count).isLowSurrogate() ? 1 : 0;
            result += (result.isEmpty() ? "=?utf-8?B?" : "\r\n =?utf-8?B?") + text.mid(position, count).toUtf8().toBase64() + "?=";
            position += count;
        }
    }
    return result;
}

QByteArray NMailText::DecodeTransfer(const QByteArray& data, const QByteArray& encoding)
{
    const QByteArray name = encoding.trimmed().toLower();
    QByteArray result = data;
    if(name == "base64")
    {
        result = QByteArray::fromBase64(data);
    }
    else if(name == "quoted-printable")
    {
        result = DecodeQuoted(data, '=');
    }
    return result;
}

QByteArray NMailText::EncodeLines(const QByteArray& data)
{
    constexpr qsizetype LINE_BYTES = 57; // become 76 letters
    QByteArray result;
    result.reserve(data.size() / 3 * 4 + data.size() / LINE_BYTES * 2 + LINE_BYTES);
    for(qsizetype position = 0; position < data.size(); position += LINE_BYTES)
    {
        result += data.mid(position, LINE_BYTES).toBase64() + "\r\n";
    }
    return result;
}

}
