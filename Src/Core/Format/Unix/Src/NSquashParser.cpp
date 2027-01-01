#include "NSquashParser.h"

#include <QtEndian>

#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 256;
constexpr quint32 NO_FRAGMENT = 0xFFFFFFFF;
constexpr quint16 EXTENDED = 7; // added to the types of inodes that have more fields

constexpr quint16 DIRECTORY = 1;
constexpr quint16 REGULAR = 2;
constexpr quint16 SYMLINK = 3;

}

class NSquashParser::NCursor final
{
public:
    NCursor(NSquashParser& parser, quint64 blockOffset, quint32 position)
        : parser(parser)
        , nextOffset(blockOffset)
    {
        LoadNext();
        if(position > static_cast<quint64>(this->data.size()))
        {
            ThrowDamaged();
        }
        this->pos = position;
    }

    [[nodiscard]] QByteArray ReadBytes(qsizetype size)
    {
        QByteArray bytes;
        while(bytes.size() < size)
        {
            if(this->pos == this->data.size())
            {
                LoadNext();
            }
            const qsizetype count = std::min(size - bytes.size(), this->data.size() - this->pos);
            bytes.append(this->data.constData() + this->pos, count);
            this->pos += count;
        }
        return bytes;
    }

    template <typename TNumber>
    [[nodiscard]] TNumber Read()
    {
        const TNumber value = qFromLittleEndian<TNumber>(ReadBytes(sizeof(TNumber)).constData());
        return value;
    }

private:
    void LoadNext()
    {
        auto found = this->parser.blocks.constFind(this->nextOffset);
        if(found == this->parser.blocks.constEnd())
        {
            const auto [block, next] = this->parser.image->ReadMetadata(this->nextOffset);
            const QByteArray bytes(reinterpret_cast<const char*>(block.data()), static_cast<qsizetype>(block.size()));
            if(bytes.isEmpty())
            {
                ThrowDamaged();
            }
            found = this->parser.blocks.insert(this->nextOffset, { bytes, next });
        }
        this->data = found->first;
        this->nextOffset = found->second;
        this->pos = 0;
    }

    NSquashParser& parser;
    quint64 nextOffset = 0;
    QByteArray data;
    qsizetype pos = 0;
};

NSquashParser::NSquashParser(NFileReaderPtr file, quint64 start)
    : image(std::make_shared<NSquashImage>(std::move(file), start))
    , reader(std::make_unique<NPackedReader>())
{
}

NSquashParser::NNode NSquashParser::ReadNode(quint64 blockOffset, quint32 position)
{
    constexpr quint32 MAX_TARGET_SIZE = 65536;
    constexpr quint32 LIST_EXTRA = 3; // the stored size of a directory counts "." and ".."
    NCursor cursor(*this, this->image->GetInodeTable() + blockOffset, position);
    NNode node;
    const quint16 type = cursor.Read<quint16>();
    const quint16 permissions = cursor.Read<quint16>();
    static_cast<void>(cursor.Read<quint32>()); // owner
    node.entry.modified = NTimeDecoder::FromUnix(cursor.Read<quint32>());
    node.number = cursor.Read<quint32>();

    switch(type)
    {
    case DIRECTORY:
        node.entry.isDirectory = true;
        node.listOffset = cursor.Read<quint32>();
        static_cast<void>(cursor.Read<quint32>()); // number of links
        node.listSize = cursor.Read<quint16>();
        node.listPosition = cursor.Read<quint16>();
        break;
    case DIRECTORY + EXTENDED:
        node.entry.isDirectory = true;
        static_cast<void>(cursor.Read<quint32>()); // number of links
        node.listSize = cursor.Read<quint32>();
        node.listOffset = cursor.Read<quint32>();
        static_cast<void>(cursor.Read<quint32>()); // parent
        static_cast<void>(cursor.Read<quint16>()); // size of the index
        node.listPosition = cursor.Read<quint16>();
        break;
    case REGULAR:
    case REGULAR + EXTENDED:
        node.entry.isExecutable = NUnixMode(permissions).IsExecutable();
        ReadFileNode(node, cursor, type != REGULAR);
        break;
    case SYMLINK:
    case SYMLINK + EXTENDED:
    {
        static_cast<void>(cursor.Read<quint32>()); // number of links
        const quint32 size = cursor.Read<quint32>();
        if(size == 0 || size > MAX_TARGET_SIZE)
        {
            ThrowDamaged();
        }
        node.entry.linkTarget = NNameDecoder::Decode(cursor.ReadBytes(size));
        break;
    }
    default:
        node.isSpecial = true;
        break;
    }
    node.listSize = node.listSize > LIST_EXTRA ? node.listSize - LIST_EXTRA : 0;
    return node;
}

void NSquashParser::ReadFileNode(NNode& node, NCursor& cursor, bool isExtended)
{
    constexpr quint32 SIZE_MASK = 0x00FFFFFF;
    quint64 offset = 0;
    quint64 size = 0;
    if(isExtended)
    {
        offset = cursor.Read<quint64>();
        size = cursor.Read<quint64>();
        static_cast<void>(cursor.Read<quint64>()); // bytes in sparse blocks
        static_cast<void>(cursor.Read<quint32>()); // number of links
    }
    else
    {
        offset = cursor.Read<quint32>();
    }
    const quint32 fragment = cursor.Read<quint32>();
    const quint32 fragmentOffset = cursor.Read<quint32>();
    if(isExtended)
    {
        static_cast<void>(cursor.Read<quint32>()); // attributes
    }
    else
    {
        size = cursor.Read<quint32>();
    }

    const quint32 blockSize = this->image->GetBlockSize();
    if(size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
    {
        ThrowDamaged();
    }
    node.entry.size = static_cast<qint64>(size);
    quint64 left = size;
    while(left >= blockSize || (left > 0 && fragment == NO_FRAGMENT))
    {
        NSquashFile::NPart part;
        part.offset = offset;
        part.sizeField = cursor.Read<quint32>();
        part.size = static_cast<size_t>(std::min<quint64>(left, blockSize));
        offset += part.sizeField & SIZE_MASK;
        left -= part.size;
        node.file.blocks.push_back(part);
    }
    if(left > 0)
    {
        node.file.tail = NSquashTail{ fragment, fragmentOffset, static_cast<size_t>(left) };
    }
}

void NSquashParser::AddNode(NNode node)
{
    if(node.entry.isDirectory || !node.entry.linkTarget.isEmpty() || node.entry.size == 0)
    {
        this->reader->AddEntry(std::move(node.entry));
        return;
    }
    const quint64 size = static_cast<quint64>(node.entry.size);
    this->reader->AddFile(std::move(node.entry), size, std::nullopt, [image = this->image, file = std::move(node.file)]
                          {
                              NSourcePtr source = NSquashImage::OpenFile(image, file);
                              return source;
                          });
    const qsizetype index = this->reader->GetEntries().size() - 1;
    const auto first = this->files.constFind(node.number);
    if(first == this->files.constEnd())
    {
        this->files.insert(node.number, index);
    }
    else
    {
        this->reader->MakeHardLink(index, *first);
    }
}

void NSquashParser::ReadDirectory(const NNode& directory, const QString& prefix, int depth)
{
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 ITEM_SIZE = 8;
    constexpr quint32 MAX_ITEMS = 256;
    if(depth > MAX_DEPTH || this->visited.contains(directory.number))
    {
        ThrowDamaged();
    }
    this->visited.insert(directory.number);
    if(directory.listSize == 0)
    {
        return;
    }

    NCursor cursor(*this, this->image->GetDirectoryTable() + directory.listOffset, directory.listPosition);
    quint64 readSize = 0;
    while(readSize < directory.listSize)
    {
        const quint32 count = cursor.Read<quint32>() + 1;
        const quint32 blockOffset = cursor.Read<quint32>();
        static_cast<void>(cursor.Read<quint32>()); // the first number
        if(count == 0 || count > MAX_ITEMS)
        {
            ThrowDamaged();
        }
        readSize += HEADER_SIZE;
        for(quint32 index = 0; index < count; index++)
        {
            const quint16 position = cursor.Read<quint16>();
            static_cast<void>(cursor.Read<quint16>()); // number
            static_cast<void>(cursor.Read<quint16>()); // type
            const qsizetype nameSize = cursor.Read<quint16>() + 1;
            const QString name = NNameDecoder::Decode(cursor.ReadBytes(nameSize));
            readSize += ITEM_SIZE + static_cast<quint64>(nameSize);

            NNode node = ReadNode(blockOffset, position);
            if(node.isSpecial)
            {
                continue;
            }
            node.entry.path = prefix + name;
            AddNode(node);
            if(node.entry.isDirectory)
            {
                ReadDirectory(node, node.entry.path + QLatin1Char('/'), depth + 1);
            }
        }
    }
}

NArchiveReaderPtr NSquashParser::Parse()
{
    constexpr unsigned POSITION_BITS = 16;
    constexpr quint64 POSITION_MASK = (1ULL << POSITION_BITS) - 1;
    this->image->ReadFragmentTable();
    const quint64 root = this->image->GetRootInode();
    const NNode node = ReadNode(root >> POSITION_BITS, static_cast<quint32>(root & POSITION_MASK));
    ReadDirectory(node, QString(), 0);
    return std::move(this->reader);
}

}
