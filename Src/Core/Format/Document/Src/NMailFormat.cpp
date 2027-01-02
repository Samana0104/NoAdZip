#include "NMailFormat.h"

#include "NMailHeader.h"
#include "NMailParser.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HEAD_SIZE = 16 * 1024;

bool IsMailbox(const QByteArray& head)
{
    const qsizetype lineEnd = head.indexOf('\n');
    const bool isMailbox = head.startsWith("From ") && lineEnd > 0 && NMailHeader::IsMail(head.mid(lineEnd + 1));
    return isMailbox;
}

}

QStringList NMailFormat::GetSuffixes() const
{
    return { QStringLiteral("eml"), QStringLiteral("emlx"), QStringLiteral("mht"), QStringLiteral("mhtml"), QStringLiteral("mbox"), QStringLiteral("mbx") };
}

bool NMailFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const qsizetype lineEnd = head.indexOf('\n');
    const bool hasSize = lineEnd > 0 && std::ranges::all_of(head.left(lineEnd).trimmed(), [](char letter)
                                                            {
                                                                return letter >= '0' && letter <= '9';
                                                            });
    const bool isMatch = IsMailbox(head) || NMailHeader::IsMail(hasSize ? head.mid(lineEnd + 1) : head);
    return isMatch;
}

NArchiveReaderPtr NMailFormat::Open(const NFileReaderPtr& file) const
{
    NMailParser parser(file);
    NArchiveReaderPtr reader = IsMailbox(file->Peek(0, HEAD_SIZE)) ? parser.ParseMailbox() : parser.ParseMail();
    return reader;
}

}
