#include "NWorkerMessage.h"

#include <QIODevice>
#include <QtEndian>

namespace NoAdZip
{

QByteArray NWorkerMessage::PackRequest(const NWorkerRequest& request)
{
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream.setVersion(STREAM_VERSION);
    stream << request.archivePath << request.targetDir << request.password << request.language << request.keys << request.pack.has_value();
    if(request.pack)
    {
        const NPackRequest& pack = *request.pack;
        stream << pack.archivePath << pack.paths << pack.slotPaths << pack.values << static_cast<quint8>(pack.level) << pack.password;
    }
    const QByteArray message = AddSize(data);
    return message;
}

std::optional<NWorkerRequest> NWorkerMessage::ReadRequest(const QByteArray& data)
{
    QDataStream stream(data);
    stream.setVersion(STREAM_VERSION);
    NWorkerRequest request;
    bool isPacking = false;
    stream >> request.archivePath >> request.targetDir >> request.password >> request.language >> request.keys >> isPacking;
    if(isPacking)
    {
        NPackRequest pack;
        quint8 level = 0;
        stream >> pack.archivePath >> pack.paths >> pack.slotPaths >> pack.values >> level >> pack.password;
        pack.level = static_cast<NPackLevel>(level);
        request.pack = std::move(pack);
    }
    return stream.status() == QDataStream::Ok ? std::optional(request) : std::nullopt;
}

QByteArray NWorkerMessage::Pack(NWorkerMessageKind kind, const std::function<void(QDataStream&)>& write)
{
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream.setVersion(STREAM_VERSION);
    stream << static_cast<quint8>(kind);
    if(write)
    {
        write(stream);
    }
    const QByteArray message = AddSize(data);
    return message;
}

QByteArray NWorkerMessage::PackEntries(std::span<const NArchiveEntry> entries)
{
    const QByteArray message = Pack(NWorkerMessageKind::ENTRIES, [entries](QDataStream& stream)
                                    {
                                        for(const NArchiveEntry& entry : entries)
                                        {
                                            stream << entry.path << entry.size << entry.modified.isValid();
                                            stream << (entry.modified.isValid() ? entry.modified.toMSecsSinceEpoch() : qint64{ 0 });
                                            stream << entry.isDirectory << entry.isExecutable << entry.isHardLink << entry.isEncrypted << entry.isLinkData << entry.linkTarget;
                                        }
                                    });
    return message;
}

bool NWorkerMessage::ReadEntries(QDataStream& stream, QList<NArchiveEntry>& entries)
{
    while(!stream.atEnd())
    {
        NArchiveEntry entry;
        bool hasTime = false;
        qint64 time = 0;
        stream >> entry.path >> entry.size >> hasTime >> time;
        stream >> entry.isDirectory >> entry.isExecutable >> entry.isHardLink >> entry.isEncrypted >> entry.isLinkData >> entry.linkTarget;
        if(stream.status() != QDataStream::Ok || entry.size < NArchiveEntry::UNKNOWN_SIZE)
        {
            return false;
        }
        if(hasTime)
        {
            entry.modified = QDateTime::fromMSecsSinceEpoch(time);
        }
        entries.push_back(std::move(entry));
    }
    return true;
}

QByteArray NWorkerMessage::AddSize(const QByteArray& data)
{
    QByteArray message(sizeof(quint32), Qt::Uninitialized);
    qToLittleEndian(static_cast<quint32>(data.size()), message.data());
    message += data;
    return message;
}

}
