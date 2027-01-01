#include "NUnixNode.h"

#include "NArchiveError.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

quint32 NUnixNode::GetMode(const NPackNode& node)
{
    constexpr quint32 MODE_FOLDER = 040755;
    constexpr quint32 MODE_PROGRAM = 0100755;
    constexpr quint32 MODE_FILE = 0100644;
    constexpr quint32 MODE_LINK = 0120777;
    if(node.IsDirectory())
    {
        return MODE_FOLDER;
    }
    return node.item->IsLink() ? MODE_LINK : node.item->isExecutable ? MODE_PROGRAM
                                                                     : MODE_FILE;
}

quint32 NUnixNode::GetLinkCount(const NPackNode& node)
{
    return node.IsDirectory() ? 2 + static_cast<quint32>(std::ranges::count_if(node.children, &NPackNode::IsDirectory)) : 1;
}

qint64 NUnixNode::GetTime(const NPackNode& node)
{
    const qint64 seconds = NTimeEncoder::ToUnix(node.item ? node.item->modified : QDateTime::currentDateTimeUtc());
    return seconds;
}

quint64 NUnixNode::GetDataSize(const NPackNode& node)
{
    if(node.IsDirectory())
    {
        return 0;
    }
    return node.item->IsLink() ? static_cast<quint64>(node.item->linkTarget.toUtf8().size()) : node.item->size;
}

QByteArray NUnixNode::GetName(const NPackNode& node, qsizetype maxSize)
{
    QByteArray name = node.name.toUtf8();
    if(name.size() > maxSize)
    {
        ThrowUnsupported(node.item->path);
    }
    return name;
}

}
