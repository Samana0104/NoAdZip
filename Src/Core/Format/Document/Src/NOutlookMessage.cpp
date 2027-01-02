#include "NOutlookMessage.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NOutlookItem.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView VALUES{ "__properties_version1.0" };
constexpr QLatin1StringView ATTACHMENT{ "__attach_version1.0_#" };
constexpr QLatin1StringView OBJECT{ "__substg1.0_3701000D/" };

}

bool NOutlookMessage::IsMatch(const NCompoundStreams& streams)
{
    return streams.contains(VALUES);
}

std::unique_ptr<NPackedReader> NOutlookMessage::Open(const NCompoundStreams& streams)
{
    auto reader = std::make_unique<NPackedReader>();
    AddMail(*reader, streams, QString(), QString(), 0);
    return reader;
}

QByteArray NOutlookMessage::ReadValue(const NCompoundStreams& streams, const QString& storage, quint64 headSize, quint16 number, quint16 type)
{
    constexpr quint64 ITEM_SIZE = 16;
    QByteArray value;
    if(type == NOutlookItem::NUMBER || type == NOutlookItem::TIME)
    {
        const NFileReaderPtr list = streams.value(storage + VALUES);
        const QByteArray data = list ? NDocumentFiles::Read(*list) : QByteArray();
        NByteParser parser(data);
        parser.Skip(std::min(headSize, parser.GetLeft()));
        while(value.isEmpty() && parser.GetLeft() >= ITEM_SIZE)
        {
            const quint32 tag = parser.ReadLe32();
            parser.Skip(sizeof(quint32)); // flags
            const QByteArray bytes = parser.ReadBytes(sizeof(quint64));
            value = tag == (quint32{ number } << 16 | type) ? bytes : value;
        }
    }
    else
    {
        const QString name = QStringLiteral("__substg1.0_%1%2").arg(number, 4, 16, QLatin1Char('0')).arg(type, 4, 16, QLatin1Char('0')).toUpper().replace(QStringLiteral("__SUBSTG"), QStringLiteral("__substg"));
        const NFileReaderPtr stream = streams.value(storage + name);
        value = stream ? NDocumentFiles::Read(*stream) : value;
    }
    return value;
}

void NOutlookMessage::AddMail(NPackedReader& reader, const NCompoundStreams& streams, const QString& storage, const QString& folder, int depth)
{
    constexpr int MAX_DEPTH = 16;
    constexpr quint64 TOP_HEAD = 32;
    constexpr quint64 INNER_HEAD = 24;
    constexpr quint64 ATTACHMENT_HEAD = 8;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const NOutlookItem item([&streams, &storage, depth](quint16 number, quint16 type)
                            {
                                const QByteArray value = ReadValue(streams, storage, depth == 0 ? TOP_HEAD : INNER_HEAD, number, type);
                                return value;
                            });
    item.AddTexts(reader, folder);

    QStringList attachments;
    for(auto stream = streams.lowerBound(storage + ATTACHMENT); stream != streams.end() && stream.key().startsWith(storage + ATTACHMENT); ++stream)
    {
        const QString inner = stream.key().left(stream.key().indexOf(QLatin1Char('/'), storage.size()) + 1);
        if(!inner.isEmpty() && (attachments.isEmpty() || attachments.last() != inner))
        {
            attachments.push_back(inner);
        }
    }
    NUniquePaths paths;
    for(const QString& inner : attachments)
    {
        const NOutlookItem attachment([&streams, &inner](quint16 number, quint16 type)
                                      {
                                          const QByteArray value = ReadValue(streams, inner, ATTACHMENT_HEAD, number, type);
                                          return value;
                                      });
        QString name = attachment.GetFileName();
        name = name.isEmpty() ? QStringLiteral("attachment") : name;
        const QString path = paths.Make(NGamePack::CleanPath(folder + QStringLiteral("attachments/") + name));
        const NFileReaderPtr data = streams.value(inner + QStringLiteral("__substg1.0_37010102"));
        if(data)
        {
            NGamePack::AddStored(reader, data, path, { 0, data->GetSize() });
        }
        else if(streams.contains(inner + OBJECT + VALUES))
        {
            AddMail(reader, streams, inner + OBJECT, path + QLatin1Char('/'), depth + 1);
        }
        else
        {
            // A document that another program put into the mail
            const QString object = inner + OBJECT;
            for(auto stream = streams.lowerBound(object); stream != streams.end() && stream.key().startsWith(object); ++stream)
            {
                NGamePack::AddStored(reader, stream.value(), path + QLatin1Char('/') + stream.key().mid(object.size()), { 0, stream.value()->GetSize() });
            }
        }
    }
}

}
