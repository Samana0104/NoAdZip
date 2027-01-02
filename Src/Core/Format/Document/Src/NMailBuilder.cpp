#include "NMailBuilder.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QUrl>

#include "NMailText.h"

namespace NoAdZip
{

namespace
{

QByteArray GetType(const QString& path)
{
    struct NType
    {
        QLatin1StringView suffix;
        QByteArrayView type;
    };
    static constexpr std::array TYPES{
        NType{ QLatin1StringView("png"), "image/png" }, NType{ QLatin1StringView("jpg"), "image/jpeg" }, NType{ QLatin1StringView("jpeg"), "image/jpeg" }, NType{ QLatin1StringView("gif"), "image/gif" },
        NType{ QLatin1StringView("webp"), "image/webp" }, NType{ QLatin1StringView("pdf"), "application/pdf" }, NType{ QLatin1StringView("zip"), "application/zip" }, NType{ QLatin1StringView("mp3"), "audio/mpeg" }, NType{ QLatin1StringView("mp4"), "video/mp4" }
    };
    const auto found = std::ranges::find(TYPES, path.section(QLatin1Char('.'), -1).toLower(), &NType::suffix);
    return found == TYPES.end() ? QByteArrayLiteral("application/octet-stream") : found->type.toByteArray();
}

bool IsName(const QString& name, QLatin1StringView other)
{
    return name.compare(other, Qt::CaseInsensitive) == 0;
}

}

QByteArray NMailBuilder::MakeHeaders(const QString& lines, const QString& title)
{
    bool hasDate = false;
    bool hasTitle = false;
    QByteArray result;
    for(const QString& line : QString(lines).remove(QLatin1Char('\r')).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
    {
        const QString name = line.section(QLatin1Char(':'), 0, 0).trimmed();
        if(name.startsWith(QStringLiteral("content-"), Qt::CaseInsensitive) || IsName(name, QLatin1StringView("mime-version")) || !line.contains(QLatin1Char(':')))
        {
            continue;
        }
        hasDate = hasDate || IsName(name, QLatin1StringView("date"));
        hasTitle = hasTitle || IsName(name, QLatin1StringView("subject"));
        result += NMailText::EncodeHeader(name) + ": " + NMailText::EncodeHeader(line.section(QLatin1Char(':'), 1).trimmed()) + "\r\n";
    }
    if(!hasTitle)
    {
        result += "Subject: " + NMailText::EncodeHeader(title) + "\r\n";
    }
    if(!hasDate)
    {
        result += "Date: " + QDateTime::currentDateTime().toString(Qt::RFC2822Date).toLatin1() + "\r\n";
    }
    return result + "MIME-Version: 1.0\r\n";
}

QByteArray NMailBuilder::MakeText(const QString& text, const QByteArray& type)
{
    const QByteArray part = "Content-Type: " + type + "; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n" + NMailText::EncodeLines(text.toUtf8());
    return part;
}

QByteArray NMailBuilder::MakeFileHead(const QString& name, bool hasPlace)
{
    const QByteArray coded = QUrl::toPercentEncoding(name);
    QByteArray head = "Content-Type: " + GetType(name) + "\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: attachment; filename*=utf-8''" + coded + "\r\n";
    head += hasPlace ? "Content-Location: " + coded + "\r\n\r\n" : QByteArrayLiteral("\r\n");
    return head;
}

QByteArray NMailBuilder::Build(const NMail& mail)
{
    // Mails can be in mails, so each one has borders of its own.
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(mail.headers.toUtf8());
    hash.addData(mail.text.toUtf8());
    hash.addData(QByteArray::number(static_cast<qulonglong>(mail.files.size())));
    for(const NFile& file : mail.files)
    {
        hash.addData(file.data.left(1024));
    }
    const QByteArray border = "=_outer_" + hash.result().toHex();
    const QByteArray innerBorder = "=_inner_" + hash.result().toHex();
    QByteArray result = MakeHeaders(mail.headers, QString()) + "Content-Type: multipart/mixed; boundary=\"" + border + "\"\r\n\r\n";
    const bool isEmpty = mail.page.isEmpty() && mail.rtf.isEmpty() && mail.files.empty(); // a mail needs at least one part
    if(!mail.text.isEmpty() || !mail.page.isEmpty() || isEmpty)
    {
        result += "--" + border + "\r\nContent-Type: multipart/alternative; boundary=\"" + innerBorder + "\"\r\n\r\n";
        result += mail.text.isEmpty() && !isEmpty ? QByteArray() : "--" + innerBorder + "\r\n" + MakeText(mail.text, QByteArrayLiteral("text/plain")) + "\r\n";
        result += mail.page.isEmpty() ? QByteArray() : "--" + innerBorder + "\r\n" + MakeText(mail.page, QByteArrayLiteral("text/html")) + "\r\n";
        result += "--" + innerBorder + "--\r\n";
    }
    if(!mail.rtf.isEmpty())
    {
        result += "--" + border + "\r\n" + MakeFileHead(QStringLiteral("message.rtf"), false) + NMailText::EncodeLines(mail.rtf) + "\r\n";
    }
    for(const NFile& file : mail.files)
    {
        result += "--" + border + "\r\n";
        result += file.isMail ? "Content-Type: message/rfc822\r\n\r\n" + file.data : MakeFileHead(file.name, false) + NMailText::EncodeLines(file.data);
        result += "\r\n";
    }
    return result + "--" + border + "--\r\n";
}

}
