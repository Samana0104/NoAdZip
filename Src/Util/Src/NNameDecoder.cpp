#include "NNameDecoder.h"

#include <QStringDecoder>
#include <QtEndian>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace NoAdZip
{

namespace
{

// The code page of the system, if it is one with two bytes for a letter. All bytes are valid in the others,
// so they would hide names in another language.
unsigned GetSystemPage()
{
    unsigned page = 0;
#ifdef Q_OS_WIN
    constexpr std::array<unsigned, 4> DOUBLE_BYTE_PAGES{ NNameDecoder::JAPANESE, NNameDecoder::CHINESE, NNameDecoder::KOREAN, 950 };
    const unsigned systemPage = GetACP();
    if(std::ranges::find(DOUBLE_BYTE_PAGES, systemPage) != DOUBLE_BYTE_PAGES.end())
    {
        page = systemPage;
    }
#endif
    return page;
}

}

QString NNameDecoder::Decode(const QByteArray& name, unsigned preferred, unsigned singleByte)
{
    QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString text = utf8.decode(name);
    if(!utf8.hasError())
    {
        return text;
    }
    for(const unsigned page : { preferred, GetSystemPage(), KOREAN, JAPANESE, CHINESE, singleByte })
    {
        const std::optional<QString> converted = page == 0 ? std::nullopt : Convert(name, page);
        if(converted)
        {
            return *converted;
        }
    }
    return QString::fromLatin1(name);
}

QString NNameDecoder::DecodeUtf16(const QByteArray& name)
{
    QString text(name.size() / 2, Qt::Uninitialized);
    qFromLittleEndian<char16_t>(name.constData(), text.size(), text.data());
    return text;
}

#ifdef Q_OS_WIN

std::optional<QString> NNameDecoder::Convert(const QByteArray& name, unsigned codePage)
{
    std::optional<QString> text;
    const int size = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, name.constData(), static_cast<int>(name.size()), nullptr, 0);
    if(size > 0)
    {
        std::vector<wchar_t> letters(static_cast<size_t>(size));
        MultiByteToWideChar(codePage, 0, name.constData(), static_cast<int>(name.size()), letters.data(), size);
        text = QString::fromWCharArray(letters.data(), size);
    }
    return text;
}

std::optional<QByteArray> NNameDecoder::Encode(const QString& text, unsigned codePage)
{
    std::optional<QByteArray> name;
    const std::wstring letters = text.toStdWString();
    BOOL isReplaced = FALSE;
    const int size = WideCharToMultiByte(codePage, WC_NO_BEST_FIT_CHARS, letters.data(), static_cast<int>(letters.size()), nullptr, 0, nullptr, &isReplaced);
    if(size > 0 && !isReplaced)
    {
        name = QByteArray(size, Qt::Uninitialized);
        WideCharToMultiByte(codePage, 0, letters.data(), static_cast<int>(letters.size()), name->data(), size, nullptr, nullptr);
    }
    return name;
}

#else

namespace
{

constexpr size_t MAX_BYTES_PER_LETTER = 4;

std::optional<QByteArray> RunIconv(const QByteArray& text, const QByteArray& from, const QByteArray& to)
{
    std::optional<QByteArray> result;
    const iconv_t converter = iconv_open(to.constData(), from.constData());
    if(converter == reinterpret_cast<iconv_t>(-1))
    {
        return result;
    }
    QByteArray source = text;
    QByteArray target(text.size() * static_cast<qsizetype>(MAX_BYTES_PER_LETTER), Qt::Uninitialized);
    char* input = source.data();
    char* output = target.data();
    size_t inputLeft = static_cast<size_t>(source.size());
    size_t outputLeft = static_cast<size_t>(target.size());
    if(iconv(converter, &input, &inputLeft, &output, &outputLeft) != static_cast<size_t>(-1) && inputLeft == 0)
    {
        target.chop(static_cast<qsizetype>(outputLeft));
        result = target;
    }
    iconv_close(converter);
    return result;
}

QByteArray GetPageName(unsigned codePage)
{
    return codePage == NNameDecoder::MAC ? QByteArrayLiteral("MACINTOSH") : "CP" + QByteArray::number(codePage);
}

}

std::optional<QString> NNameDecoder::Convert(const QByteArray& name, unsigned codePage)
{
    std::optional<QString> text;
    const std::optional<QByteArray> utf8 = RunIconv(name, GetPageName(codePage), "UTF-8");
    if(utf8)
    {
        text = QString::fromUtf8(*utf8);
    }
    return text;
}

std::optional<QByteArray> NNameDecoder::Encode(const QString& text, unsigned codePage)
{
    const std::optional<QByteArray> name = RunIconv(text.toUtf8(), "UTF-8", GetPageName(codePage));
    return name;
}

#endif

}
