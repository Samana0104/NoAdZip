#include "NMailParser.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMailText.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 20;

QString GetSuffix(const QByteArray& type)
{
    struct NType
    {
        QByteArrayView type;
        QLatin1StringView suffix;
    };
    static constexpr std::array TYPES{
        NType{ "image/jpeg", QLatin1StringView("jpg") }, NType{ "image/svg+xml", QLatin1StringView("svg") }, NType{ "text/plain", QLatin1StringView("txt") },
        NType{ "text/calendar", QLatin1StringView("ics") }, NType{ "text/javascript", QLatin1StringView("js") }, NType{ "application/javascript", QLatin1StringView("js") },
        NType{ "application/x-javascript", QLatin1StringView("js") }, NType{ "audio/mpeg", QLatin1StringView("mp3") }, NType{ "message/rfc822", QLatin1StringView("eml") },
        NType{ "application/pkcs7-signature", QLatin1StringView("p7s") }, NType{ "application/x-pkcs7-signature", QLatin1StringView("p7s") }, NType{ "application/pgp-signature", QLatin1StringView("asc") }
    };
    const auto found = std::ranges::find(TYPES, QByteArrayView(type), &NType::type);
    QString suffix = found == TYPES.end() ? QString::fromLatin1(type.mid(type.indexOf('/') + 1)) : QString(found->suffix);
    const bool isShort = !suffix.isEmpty() && suffix.size() <= 5 && std::ranges::all_of(suffix, [](QChar letter)
                                                                                        {
                                                                                            return letter.isLetterOrNumber();
                                                                                        });
    suffix = isShort ? suffix : QStringLiteral("bin");
    return suffix;
}

// A name for a folder or a file out of any text
QString MakeName(const QString& text)
{
    constexpr qsizetype MAX_SIZE = 80;
    QString name = NProgramFile::CleanName(text.simplified()).left(MAX_SIZE).trimmed();
    while(name.endsWith(QLatin1Char('.')))
    {
        name.chop(1);
    }
    return name;
}

// The data without the line end before the next border
QByteArray TrimEnd(const QByteArray& data)
{
    qsizetype size = data.size();
    size -= size > 0 && data.at(size - 1) == '\n' ? 1 : 0;
    size -= size > 0 && data.at(size - 1) == '\r' ? 1 : 0;
    return data.left(size);
}

}

NMailParser::NMailParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

NArchiveReaderPtr NMailParser::ParseMail()
{
    constexpr size_t LINE_SIZE = 32;
    const QByteArray data = NDocumentFiles::Read(*this->file);
    // Files of Apple Mail start with a line that has only the size.
    const QByteArray firstLine = data.left(LINE_SIZE).split('\n').first();
    bool hasSize = false;
    const qsizetype size = firstLine.trimmed().toLongLong(&hasSize);
    const qsizetype start = hasSize ? firstLine.size() + 1 : 0;
    AddMail(data.mid(start, hasSize ? std::max<qsizetype>(size, 0) : -1), static_cast<quint64>(start), QString(), 0);
    return std::move(this->reader);
}

NArchiveReaderPtr NMailParser::ParseMailbox()
{
    constexpr quint64 STEP = 16 * 1024 * 1024;
    constexpr int NUMBER_SIZE = 5;
    const quint64 fileSize = this->file->GetSize();
    QByteArray data; // not split yet
    quint64 dataStart = 0;
    int number = 0;
    while(dataStart < fileSize)
    {
        // Mails start after an empty line.
        const quint64 readPos = dataStart + static_cast<quint64>(data.size());
        const bool isEnd = readPos >= fileSize;
        const qsizetype searchStart = std::max<qsizetype>(data.size() - 8, 1);
        if(!isEnd)
        {
            data += this->file->Peek(readPos, static_cast<size_t>(std::min(STEP, fileSize - readPos)));
        }
        qsizetype mailStart = 0;
        qsizetype next = data.indexOf("\nFrom ", searchStart);
        while(next >= 0 || (isEnd && mailStart < data.size()))
        {
            const bool isBorder = next < 0 || data.at(next - 1) == '\n' || (next > 1 && data.at(next - 1) == '\r' && data.at(next - 2) == '\n');
            if(isBorder)
            {
                const qsizetype mailEnd = next < 0 ? data.size() : next + 1;
                const qsizetype lineEnd = data.indexOf('\n', mailStart);
                if(lineEnd >= 0 && lineEnd < mailEnd)
                {
                    const QByteArray mail = data.mid(lineEnd + 1, mailEnd - lineEnd - 1);
                    const QString subject = MakeName(NMailHeader(mail).GetText("subject"));
                    number++;
                    const QString folder = QStringLiteral("%1 ").arg(number, NUMBER_SIZE, 10, QLatin1Char('0')) + subject;
                    AddMail(mail, dataStart + static_cast<quint64>(lineEnd) + 1, folder.trimmed() + QLatin1Char('/'), 0);
                }
                mailStart = mailEnd;
            }
            next = next < 0 ? -1 : data.indexOf("\nFrom ", next + 1);
        }
        data.remove(0, mailStart);
        dataStart += static_cast<quint64>(mailStart);
        if(static_cast<quint64>(data.size()) > NDocumentFiles::MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    return std::move(this->reader);
}

void NMailParser::AddMail(const QByteArray& data, quint64 offset, const QString& folder, int depth)
{
    NDocumentFiles::AddText(*this->reader, this->paths.Make(folder + QStringLiteral("headers.txt")), NMailHeader(data).ToText());
    AddPart(data, offset, folder, depth);
}

void NMailParser::AddPart(const QByteArray& data, quint64 offset, const QString& folder, int depth)
{
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const NMailHeader header(data);
    const NMailHeader::NField type = header.GetField("content-type");
    const NMailHeader::NField place = header.GetField("content-disposition");
    const QByteArray body = data.mid(header.GetSize());
    const quint64 bodyStart = offset + static_cast<quint64>(header.GetSize());
    const QByteArray encoding = header.Get("content-transfer-encoding").trimmed().toLower();
    const bool isPlain = encoding.isEmpty() || encoding == "7bit" || encoding == "8bit" || encoding == "binary";
    const QByteArray border = "--" + type.settings.value("boundary").toUtf8();
    const bool isAttached = place.value == "attachment" || place.settings.contains("filename") || type.settings.contains("name");
    if(type.value.startsWith("multipart/") && border.size() > 2)
    {
        qsizetype partStart = -1;
        qsizetype position = 0;
        bool isLast = false;
        while(!isLast)
        {
            // Borders are lines of their own. A file that was cut has none at the end.
            qsizetype next = body.indexOf(border, position);
            if(next > 0 && body.at(next - 1) != '\n')
            {
                position = next + 1;
                continue;
            }
            if(partStart >= 0)
            {
                AddPart(TrimEnd(body.mid(partStart, next < 0 ? -1 : next - partStart)), bodyStart + static_cast<quint64>(partStart), folder, depth + 1);
            }
            isLast = next < 0 || body.mid(next + border.size(), 2) == "--";
            const qsizetype lineEnd = isLast ? -1 : body.indexOf('\n', next);
            isLast = isLast || lineEnd < 0;
            partStart = lineEnd + 1;
            position = lineEnd + 1;
        }
    }
    else if(type.value == "message/rfc822" && isPlain)
    {
        const QString subject = MakeName(NMailHeader(body).GetText("subject"));
        AddMail(body, bodyStart, this->paths.Make(folder + (subject.isEmpty() ? QStringLiteral("message") : subject)) + QLatin1Char('/'), depth + 1);
    }
    else if(!isAttached && (type.value.isEmpty() || type.value == "text/plain" || type.value == "text/html"))
    {
        AddBody(body, header, type, folder);
    }
    else
    {
        AddAttachment(body, bodyStart, header, type, folder);
    }
}

void NMailParser::AddBody(const QByteArray& data, const NMailHeader& header, const NMailHeader::NField& type, const QString& folder)
{
    const bool isHtml = type.value == "text/html";
    const QString text = NMailText::Decode(NMailText::DecodeTransfer(data, header.Get("content-transfer-encoding")), type.settings.value("charset").toLatin1());
    if(!text.trimmed().isEmpty())
    {
        // Browsers believe the mark at the start of the text more than the charset in it.
        NDocumentFiles::AddText(*this->reader, this->paths.Make(folder + (isHtml ? QStringLiteral("message.html") : QStringLiteral("message.txt"))), text);
    }
}

void NMailParser::AddAttachment(const QByteArray& data, quint64 offset, const NMailHeader& header, const NMailHeader::NField& type, const QString& folder)
{
    const NMailHeader::NField place = header.GetField("content-disposition");
    QString name = place.settings.value("filename", type.settings.value("name"));
    if(name.isEmpty())
    {
        name = QString::fromUtf8(NMailText::DecodeQuoted(header.Get("content-location"), '%')).section(QLatin1Char('/'), -1).section(QLatin1Char('?'), 0, 0);
    }
    name = MakeName(name);
    if(name.isEmpty())
    {
        name = QStringLiteral("part.") + GetSuffix(type.value);
    }
    else if(!name.contains(QLatin1Char('.')))
    {
        name += QLatin1Char('.') + GetSuffix(type.value);
    }
    const QByteArray encoding = header.Get("content-transfer-encoding");
    const QByteArray lower = encoding.trimmed().toLower();
    const bool isCoded = lower == "base64" || lower == "quoted-printable";
    const QString path = this->paths.Make(folder + QStringLiteral("attachments/") + name);
    const NExtent extent{ offset, static_cast<quint64>(data.size()) };
    if(isCoded)
    {
        NGamePack::AddMade(*this->reader, path, NArchiveEntry::UNKNOWN_SIZE, [file = this->file, extent, encoding]
                           {
                               const QByteArray decoded = NMailText::DecodeTransfer(file->ReadBlock(extent.offset, extent.size), encoding);
                               return decoded;
                           });
    }
    else
    {
        NGamePack::AddStored(*this->reader, this->file, path, extent);
    }
}

}
