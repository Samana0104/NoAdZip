#include "NVolume.h"

#include "NArchiveError.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

std::optional<NVolume::NNode> NVolume::MakeNode(quint32 mode, quint64 size, qint64 seconds, quint64 linkCount)
{
    const NUnixMode type(mode);
    if(!type.IsDirectory() && !type.IsFile() && !type.IsSymLink())
    {
        return std::nullopt;
    }
    if(size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
    {
        ThrowDamaged();
    }
    NNode node;
    node.entry.modified = NTimeDecoder::FromUnix(seconds);
    node.entry.isDirectory = type.IsDirectory();
    node.entry.isExecutable = type.IsExecutable();
    if(!type.IsDirectory())
    {
        node.entry.size = static_cast<qint64>(size);
        node.entry.isLinkData = type.IsSymLink();
        node.hasData = true;
        node.hasLinks = type.IsFile() && linkCount > 1;
    }
    return node;
}

}
