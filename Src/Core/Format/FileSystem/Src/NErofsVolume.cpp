#include "NErofsVolume.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

NErofsVolume::NErofsVolume(NFileReaderPtr file)
    : image(std::move(file))
{
}

bool NErofsVolume::IsMatch(const NFileReader& file)
{
    constexpr quint64 SUPER_OFFSET = 1024;
    const bool isMatch = file.Peek(SUPER_OFFSET, 4) == QByteArrayLiteral("\xE2\xE1\xF5\xE0");
    return isMatch;
}

quint64 NErofsVolume::GetRoot() const
{
    const quint64 root = this->image.GetRoot();
    return root;
}

std::optional<NVolume::NNode> NErofsVolume::ReadNode(quint64 id)
{
    const NErofsImage::NInode inode = this->image.ReadInode(id);
    std::optional<NNode> node = MakeNode(inode.mode, inode.size, inode.seconds, inode.linkCount);
    return node;
}

// Each block has the numbers first, and then the names without a mark between them.
std::vector<NVolume::NName> NErofsVolume::ReadNames(quint64 id)
{
    constexpr quint64 ITEM_SIZE = 12;
    constexpr quint64 MAX_SIZE = 1ULL << 30;
    const NErofsImage::NInode inode = this->image.ReadInode(id);
    if(inode.size > MAX_SIZE)
    {
        ThrowDamaged();
    }
    const quint64 blockSize = this->image.GetDirectoryBlockSize();
    const NSourcePtr source = this->image.OpenData(inode);
    std::vector<NName> names;
    for(quint64 position = 0; position < inode.size; position += blockSize)
    {
        const quint64 size = std::min(blockSize, inode.size - position);
        QByteArray block(static_cast<qsizetype>(size), Qt::Uninitialized);
        source->ReadExact(reinterpret_cast<quint8*>(block.data()), static_cast<size_t>(size));
        NByteParser parser(block);
        quint64 count = 1;
        quint64 child = 0;
        quint64 nameStart = 0;
        for(quint64 index = 0; index <= count; index++)
        {
            quint64 nextChild = 0;
            quint64 end = size;
            if(index < count)
            {
                parser.Seek(index * ITEM_SIZE);
                nextChild = parser.ReadLe64();
                end = parser.ReadLe16();
            }
            if(index == 0)
            {
                count = end / ITEM_SIZE;
                if(count == 0 || end > size)
                {
                    ThrowDamaged();
                }
            }
            else
            {
                if(end < nameStart || end > size)
                {
                    ThrowDamaged();
                }
                QByteArray name = block.sliced(static_cast<qsizetype>(nameStart), static_cast<qsizetype>(end - nameStart));
                const qsizetype zero = name.indexOf('\0'); // after the last name
                name.truncate(zero < 0 ? name.size() : zero);
                names.push_back({ child, NNameDecoder::Decode(name) });
            }
            child = nextChild;
            nameStart = end;
        }
    }
    return names;
}

NSourcePtr NErofsVolume::OpenData(quint64 id) const
{
    NSourcePtr source = this->image.OpenData(this->image.ReadInode(id));
    return source;
}

}
