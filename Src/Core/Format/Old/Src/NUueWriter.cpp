#include "NUueWriter.h"

#include "NArchiveError.h"
#include "NCrc32.h"

namespace NoAdZip
{

namespace
{

constexpr size_t LINE_SIZE = 45; // bytes, which get 60 characters

enum class NTextKind
{
    UU,
    XX,
    BASE64,
    YENC
};

// Six bits as a character. Many programs lose spaces, so 0 is another one.
char ToCharacter(const quint32 bits, const NTextKind kind)
{
    constexpr quint32 MASK = 0x3F;
    constexpr QByteArrayView XX_LETTERS{ "+-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" };
    const quint32 value = bits & MASK;
    return kind == NTextKind::XX ? XX_LETTERS[value] : value == 0 ? '`'
                                                                  : static_cast<char>(' ' + value);
}

QByteArray EncodeUu(const std::span<const quint8> data, const NTextKind kind)
{
    QByteArray text;
    for(size_t start = 0; start < data.size(); start += LINE_SIZE)
    {
        const size_t count = std::min(LINE_SIZE, data.size() - start);
        text += ToCharacter(static_cast<quint32>(count), kind);
        for(size_t pos = start; pos < start + count; pos += 3)
        {
            const auto get = [&](const size_t index) -> quint32
            {
                return index < start + count ? data[index] : 0;
            };
            const quint32 bits = get(pos) << 16 | get(pos + 1) << 8 | get(pos + 2);
            text += ToCharacter(bits >> 18, kind);
            text += ToCharacter(bits >> 12, kind);
            text += ToCharacter(bits >> 6, kind);
            text += ToCharacter(bits, kind);
        }
        text += '\n';
    }
    return text;
}

QByteArray EncodeBase64(const std::span<const quint8> data)
{
    constexpr qsizetype LETTERS = 76; // on a line, as in mails
    const QByteArray letters = QByteArrayView(data.data(), static_cast<qsizetype>(data.size())).toByteArray().toBase64();
    QByteArray text;
    text.reserve(letters.size() + letters.size() / LETTERS + 1);
    for(qsizetype pos = 0; pos < letters.size(); pos += LETTERS)
    {
        text += QByteArrayView(letters).sliced(pos, std::min(LETTERS, letters.size() - pos));
        text += '\n';
    }
    return text;
}

// Lines for news groups. They keep their length from one piece of data to the next.
class NYencText final
{
public:
    static constexpr int LINE_LENGTH = 128;

    [[nodiscard]] QByteArray Encode(const std::span<const quint8> data)
    {
        constexpr quint8 SHIFT = 42;
        constexpr quint8 ESCAPE_SHIFT = 64;
        QByteArray text;
        text.reserve(static_cast<qsizetype>(data.size() + data.size() / 32));
        for(const quint8 byte : data)
        {
            const char letter = static_cast<char>(byte + SHIFT);
            const bool isEdge = this->column == 0 || this->column >= LINE_LENGTH - 1;
            const bool isEscape = letter == '\0' || letter == '\n' || letter == '\r' || letter == '=' || (this->column == 0 && letter == '.') || (isEdge && (letter == ' ' || letter == '\t'));
            if(isEscape)
            {
                text += '=';
            }
            text += isEscape ? static_cast<char>(letter + ESCAPE_SHIFT) : letter;
            this->column += isEscape ? 2 : 1;
            if(this->column >= LINE_LENGTH)
            {
                text += "\r\n";
                this->column = 0;
            }
        }
        return text;
    }

    [[nodiscard]] bool IsInLine() const
    {
        return this->column > 0;
    }

private:
    int column = 0;
};

}

QStringList NUueWriter::GetSuffixes() const
{
    return { QStringLiteral("uue"), QStringLiteral("uu"), QStringLiteral("xxe"), QStringLiteral("b64"), QStringLiteral("yenc") };
}

void NUueWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    // Whole lines of both forms with letters
    constexpr size_t BUFFER_SIZE = LINE_SIZE * 19 * 1024;
    const NTextKind kind = job.suffix == QStringLiteral("xxe") ? NTextKind::XX : job.suffix == QStringLiteral("b64") ? NTextKind::BASE64
                                                                             : job.suffix == QStringLiteral("yenc")  ? NTextKind::YENC
                                                                                                                     : NTextKind::UU;
    const QList<NPackItem> files = job.GetFiles();
    if(kind == NTextKind::BASE64 && files.size() != 1)
    {
        throw NArchiveError(NArchiveErrorKind::NEEDS_CONTAINER); // It has no names.
    }
    std::vector<quint8> buffer(BUFFER_SIZE);
    for(const NPackItem& file : files)
    {
        const QByteArray name = file.path.section(QLatin1Char('/'), -1).toUtf8();
        const QByteArray fileSize = QByteArray::number(NPackInput::GetSize(file));
        if(kind == NTextKind::YENC)
        {
            out.Write("=ybegin line=" + QByteArray::number(NYencText::LINE_LENGTH) + " size=" + fileSize + " name=" + name + "\r\n");
        }
        else if(kind != NTextKind::BASE64)
        {
            out.Write((file.isExecutable ? QByteArrayLiteral("begin 755 ") : QByteArrayLiteral("begin 644 ")) + name + '\n');
        }
        const NSourcePtr source = input.Open(file);
        NYencText news;
        quint32 crc = 0;
        size_t size = 0;
        do
        {
            size = source->ReadFully(buffer.data(), buffer.size());
            const std::span<const quint8> data = std::span(buffer).first(size);
            crc = NCrc32::Update(crc, data.data(), data.size());
            out.Write(kind == NTextKind::YENC ? news.Encode(data) : kind == NTextKind::BASE64 ? EncodeBase64(data)
                                                                                              : EncodeUu(data, kind));
            input.GetMonitor().Advance(size);
        } while(size == buffer.size());
        if(kind == NTextKind::YENC)
        {
            out.Write((news.IsInLine() ? QByteArrayLiteral("\r\n") : QByteArray()) + "=yend size=" + fileSize + " crc32=" + QByteArray::number(crc, 16).rightJustified(8, '0') + "\r\n");
        }
        else if(kind != NTextKind::BASE64)
        {
            out.Write(QByteArray(1, ToCharacter(0, kind)) + "\nend\n");
        }
    }
}

}
