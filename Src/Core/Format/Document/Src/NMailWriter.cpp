#include "NMailWriter.h"

#include <QLocale>

#include "NArchiveError.h"
#include "NMailBuilder.h"
#include "NMailHeader.h"
#include "NMailText.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT_HEADERS{ "headers" };
constexpr QLatin1StringView SLOT_TEXT{ "text" };
constexpr QLatin1StringView SLOT_PAGE{ "page" };
constexpr QLatin1StringView SLOT_TITLE{ "title" };
constexpr QLatin1StringView MAILBOX{ "mbox" };
constexpr qint64 BLOCK_SIZE = 57 * 16 * 1024; // whole lines of Base64

QString ReadText(const NPackItem* item, const NPackInput& input)
{
    const QString text = item == nullptr ? QString() : NNameDecoder::Decode(input.Read(*item)).remove(QChar::ByteOrderMark);
    return text;
}

}

QStringList NMailWriter::GetSuffixes() const
{
    return { QStringLiteral("eml"), QStringLiteral("mht"), QStringLiteral("mhtml"), QString(MAILBOX) };
}

QList<NPackSlot> NMailWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places;
    if(suffix == MAILBOX)
    {
        places = { { .key = NPackSlot::MAIN, .patterns = { QStringLiteral("*.eml") }, .isRequired = true, .choices = {}, .value = {} } };
    }
    else
    {
        places = { { .key = SLOT_HEADERS, .kind = NSlotKind::ONE_FILE, .patterns = { QStringLiteral("/headers.txt") }, .choices = {}, .value = {} },
                   { .key = SLOT_TEXT, .kind = NSlotKind::ONE_FILE, .patterns = { QStringLiteral("/message.txt") }, .choices = {}, .value = {} },
                   { .key = SLOT_PAGE, .kind = NSlotKind::ONE_FILE, .patterns = { QStringLiteral("/message.html"), QStringLiteral("/index.html") }, .choices = {}, .value = {} },
                   { .key = NPackSlot::MAIN, .patterns = {}, .choices = {}, .value = {} },
                   { .key = SLOT_TITLE, .kind = NSlotKind::ONE_TEXT, .patterns = {}, .choices = {}, .value = {} } };
    }
    return places;
}

bool NMailWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMailWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.suffix == MAILBOX)
    {
        WriteMailbox(job, input, out);
    }
    else
    {
        WriteMail(job, input, out);
    }
}

void NMailWriter::WriteMail(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    const NPackItem* const headers = job.FindFile(SLOT_HEADERS);
    const NPackItem* const text = job.FindFile(SLOT_TEXT);
    const NPackItem* const page = job.FindFile(SLOT_PAGE);
    const QList<NPackItem> files = job.GetFiles();

    out.Write(NMailBuilder::MakeHeaders(ReadText(headers, input), job.values.value(SLOT_TITLE)));

    // Borders must not appear in the parts. All parts are Base64, which has no underscores.
    const QByteArray border = QByteArrayLiteral("=_outer_part");
    const QByteArray innerBorder = QByteArrayLiteral("=_inner_part");
    const bool isPage = job.suffix != QLatin1StringView("eml");
    out.Write("Content-Type: multipart/" + QByteArray(isPage ? "related" : "mixed") + "; boundary=\"" + border + "\"\r\n\r\n");
    if(text != nullptr && page != nullptr)
    {
        out.Write("--" + border + "\r\nContent-Type: multipart/alternative; boundary=\"" + innerBorder + "\"\r\n\r\n--" + innerBorder + "\r\n");
        out.Write(NMailBuilder::MakeText(ReadText(text, input), QByteArrayLiteral("text/plain")));
        out.Write("\r\n--" + innerBorder + "\r\n");
        out.Write(NMailBuilder::MakeText(ReadText(page, input), QByteArrayLiteral("text/html")));
        out.Write("\r\n--" + innerBorder + "--\r\n");
    }
    else if(text != nullptr || page != nullptr)
    {
        out.Write("--" + border + "\r\n");
        out.Write(NMailBuilder::MakeText(ReadText(text != nullptr ? text : page, input), text != nullptr ? QByteArrayLiteral("text/plain") : QByteArrayLiteral("text/html")));
    }
    for(const NPackItem& item : files)
    {
        out.Write("\r\n--" + border + "\r\n" + NMailBuilder::MakeFileHead(item.path.section(QLatin1Char('/'), -1), isPage));
        const NSourcePtr source = input.Open(item);
        QByteArray block(BLOCK_SIZE, Qt::Uninitialized);
        for(size_t count = source->ReadFully(reinterpret_cast<quint8*>(block.data()), static_cast<size_t>(BLOCK_SIZE)); count > 0; count = source->ReadFully(reinterpret_cast<quint8*>(block.data()), static_cast<size_t>(BLOCK_SIZE)))
        {
            out.Write(NMailText::EncodeLines(block.left(static_cast<qsizetype>(count))));
            input.GetMonitor().Advance(count);
        }
    }
    out.Write("\r\n--" + border + "--\r\n");
}

void NMailWriter::WriteMailbox(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    for(const NPackItem& item : job.GetFiles())
    {
        const QByteArray mail = input.Read(item);
        if(!NMailHeader::IsMail(mail))
        {
            ThrowUnsupported(item.path);
        }
        const QDateTime time = QDateTime::fromString(QString::fromLatin1(NMailHeader(mail).Get("date")).section(QLatin1Char('('), 0, 0).trimmed(), Qt::RFC2822Date);
        const QString date = QLocale::c().toString((time.isValid() ? time : item.modified).toUTC(), QStringLiteral("ddd MMM dd HH:mm:ss yyyy"));
        out.Write("From - " + date.toLatin1() + "\n");
        // Lines that look like the start of the next mail get a mark.
        for(const QByteArray& line : mail.split('\n'))
        {
            QByteArray plain = line;
            while(plain.startsWith('>'))
            {
                plain.remove(0, 1);
            }
            out.Write((plain.startsWith("From ") ? ">" + line : line) + "\n");
        }
        out.Write(QByteArrayLiteral("\n"));
    }
}

}
