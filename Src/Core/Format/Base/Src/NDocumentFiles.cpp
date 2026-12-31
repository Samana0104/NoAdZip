#include "NDocumentFiles.h"

#include "NGamePack.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

// The letters from 0x80 to 0x9F, which are different from Latin-1
constexpr std::u16string_view WESTERN_LETTERS = u"\u20AC\u0081\u201A\u0192\u201E\u2026\u2020\u2021\u02C6\u2030\u0160\u2039\u0152\u008D\u017D\u008F"
                                                u"\u0090\u2018\u2019\u201C\u201D\u2022\u2013\u2014\u02DC\u2122\u0161\u203A\u0153\u009D\u017E\u0178";

[[nodiscard]] QString DecodeWestern(const QByteArray& bytes)
{
    constexpr char16_t FIRST = 0x80;
    QString text = QString::fromLatin1(bytes);
    for(QChar& letter : text)
    {
        const size_t index = static_cast<size_t>(letter.unicode()) - FIRST;
        if(letter.unicode() >= FIRST && index < WESTERN_LETTERS.size())
        {
            letter = WESTERN_LETTERS[index];
        }
    }
    return text;
}

}

QByteArray NDocumentFiles::Read(const NFileReader& stream)
{
    if(stream.GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray data = stream.ReadBlock(0, stream.GetSize());
    return data;
}

NFileReaderPtr NDocumentFiles::Wrap(const NFileReaderPtr& container, const QByteArray& data)
{
    NFileReaderPtr file = std::make_shared<NFileReader>(container, static_cast<quint64>(data.size()), [data](quint64 offset, quint8* out, size_t size)
                                                        {
                                                            const size_t total = static_cast<size_t>(data.size());
                                                            const size_t start = static_cast<size_t>(std::min<quint64>(offset, total));
                                                            const size_t count = std::min(size, total - start);
                                                            std::memcpy(out, data.constData() + start, count);
                                                            return count;
                                                        });
    return file;
}

void NDocumentFiles::AddText(NPackedReader& reader, const QString& path, QString text)
{
    if(text.trimmed().isEmpty())
    {
        return;
    }
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n')).replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    NGamePack::AddText(reader, path, (QChar(QChar::ByteOrderMark) + text).toUtf8());
}

QString NDocumentFiles::DecodePage(const QByteArray& bytes, unsigned codePage)
{
    std::optional<QString> text;
    if(codePage != 0 && codePage != NNameDecoder::WESTERN)
    {
        text = NNameDecoder::Convert(bytes, codePage);
    }
    const QString result = text ? *text : DecodeWestern(bytes);
    return result;
}

unsigned NDocumentFiles::GetPage(quint16 language)
{
    struct NPage
    {
        quint16 language;
        unsigned page;
    };
    // By the lower ten bits, without the country
    static constexpr std::array PAGES{ NPage{ 0x01, 1256 }, NPage{ 0x02, 1251 }, NPage{ 0x04, 936 }, NPage{ 0x05, 1250 }, NPage{ 0x08, 1253 }, NPage{ 0x0D, 1255 }, NPage{ 0x0E, 1250 }, NPage{ 0x11, 932 }, NPage{ 0x12, 949 }, NPage{ 0x15, 1250 }, NPage{ 0x18, 1250 }, NPage{ 0x19, 1251 }, NPage{ 0x1B, 1250 }, NPage{ 0x1E, 874 }, NPage{ 0x1F, 1254 }, NPage{ 0x22, 1251 }, NPage{ 0x24, 1250 }, NPage{ 0x25, 1257 }, NPage{ 0x26, 1257 }, NPage{ 0x27, 1257 }, NPage{ 0x2A, 1258 } };
    constexpr quint16 LANGUAGE_MASK = 0x3FF;
    constexpr quint16 TAIWAN = 0x404;
    constexpr quint16 HONG_KONG = 0xC04;
    constexpr unsigned TRADITIONAL_PAGE = 950;
    const auto found = std::ranges::find(PAGES, language & LANGUAGE_MASK, &NPage::language);
    unsigned page = found == PAGES.end() ? NNameDecoder::WESTERN : found->page;
    if(language == TAIWAN || language == HONG_KONG)
    {
        page = TRADITIONAL_PAGE;
    }
    return page;
}

QByteArray NDocumentFiles::QuoteCell(const QByteArray& text)
{
    const bool isPlain = !text.isEmpty() && !text.contains('"') && !text.contains(',') && !text.contains('\n') && !text.contains('\r');
    const QByteArray cell = isPlain ? text : '"' + QByteArray(text).replace("\"", "\"\"") + '"';
    return cell;
}

}
