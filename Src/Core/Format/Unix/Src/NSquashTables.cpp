#include "NSquashTables.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 TYPE_FOLDER = 1;
constexpr quint16 TYPE_FILE = 2;
constexpr quint16 TYPE_LINK = 3;
constexpr quint16 LARGE = 7;             // added to the types of inodes with larger fields
constexpr quint32 EMPTY_FOLDER_SIZE = 3; // as if "." and ".." were in the list

}

NSquashMetadata::NSquashMetadata(NPack pack)
    : pack(std::move(pack))
{
}

void NSquashMetadata::Add(std::span<const quint8> data)
{
    while(!data.empty())
    {
        const size_t count = std::min(data.size(), BLOCK_SIZE - this->pending.size());
        this->pending.insert(this->pending.end(), data.begin(), data.begin() + static_cast<ptrdiff_t>(count));
        data = data.subspan(count);
        if(this->pending.size() == BLOCK_SIZE)
        {
            EndBlock();
        }
    }
}

quint32 NSquashMetadata::GetBlockPos() const
{
    return static_cast<quint32>(this->packed.size());
}

quint16 NSquashMetadata::GetOffset() const
{
    return static_cast<quint16>(this->pending.size());
}

void NSquashMetadata::EndBlock()
{
    constexpr quint16 STORED_FLAG = 0x8000;
    this->starts.push_back(this->packed.size());
    std::vector<quint8> block = this->pack(this->pending);
    const bool isPacked = !block.empty() && block.size() < this->pending.size();
    const std::vector<quint8>& data = isPacked ? block : this->pending;
    std::array<quint8, sizeof(quint16)> header{};
    qToLittleEndian(static_cast<quint16>(data.size() | (isPacked ? 0 : STORED_FLAG)), header.data());
    this->packed.insert(this->packed.end(), header.begin(), header.end());
    this->packed.insert(this->packed.end(), data.begin(), data.end());
    this->pending.clear();
}

std::vector<quint64> NSquashMetadata::Finish(NByteSink& sink)
{
    if(!this->pending.empty())
    {
        EndBlock();
    }
    sink.Write(this->packed);
    return this->starts;
}

NSquashTables::NSquashTables(const NPackTree& tree, const std::vector<NSquashPackedFile>& files, NSquashMetadata& inodes, NSquashMetadata& folders)
    : files(files)
    , inodes(inodes)
    , folders(folders)
    , numbers(tree.GetNodes().size())
    , places(tree.GetNodes().size())
{
    AddNumbers(tree.GetRoot());
    AddNode(tree.GetRoot());
    const NPlace& root = this->places[tree.GetRoot().index];
    this->rootInode = quint64{ root.block } << 16 | root.offset;
}

quint64 NSquashTables::GetRootInode() const
{
    return this->rootInode;
}

void NSquashTables::AddNumbers(const NPackNode& node)
{
    for(const NPackNode* child : node.children)
    {
        AddNumbers(*child);
    }
    this->numbers[node.index] = ++this->lastNumber;
}

quint16 NSquashTables::GetType(const NPackNode& node)
{
    return node.IsDirectory() ? TYPE_FOLDER : node.item->IsLink() ? TYPE_LINK
                                                                  : TYPE_FILE;
}

void NSquashTables::AddNode(const NPackNode& node)
{
    constexpr quint16 READ_MODE = 0644;
    constexpr quint16 EXECUTE_MODE = 0755;
    constexpr quint16 LINK_MODE = 0777;
    for(const NPackNode* child : node.children)
    {
        AddNode(*child);
    }
    const quint16 type = GetType(node);
    // What is different for each type comes behind this.
    NByteBuilder rest;
    quint16 inodeType = type;
    if(type == TYPE_FOLDER)
    {
        AddFolder(node, rest);
        inodeType = LARGE + TYPE_FOLDER;
    }
    else if(type == TYPE_FILE)
    {
        AddFile(node, rest);
        inodeType = LARGE + TYPE_FILE;
    }
    else
    {
        const QByteArray target = node.item->linkTarget.toUtf8();
        rest.AddLe(quint32{ 1 });
        rest.AddLe(static_cast<quint32>(target.size()));
        rest.AddBytes(target);
    }
    const bool isExecutable = type == TYPE_FOLDER || (type == TYPE_FILE && node.item->isExecutable);
    const qint64 modified = node.item ? NTimeEncoder::ToUnix(node.item->modified) : NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc());
    NByteBuilder inode;
    inode.AddLe(inodeType);
    inode.AddLe(type == TYPE_LINK ? LINK_MODE : isExecutable ? EXECUTE_MODE
                                                             : READ_MODE);
    inode.AddLe(quint16{ 0 }); // the first owner
    inode.AddLe(quint16{ 0 });
    inode.AddLe(static_cast<quint32>(std::clamp<qint64>(modified, 0, std::numeric_limits<quint32>::max())));
    inode.AddLe(this->numbers[node.index]);
    inode.AddBytes(rest.GetBytes());
    this->places[node.index] = { this->inodes.GetBlockPos(), this->inodes.GetOffset(), type };
    this->inodes.Add(inode.GetBytes());
}

void NSquashTables::AddFile(const NPackNode& node, NByteBuilder& inode)
{
    constexpr quint32 NO_ATTRIBUTES = 0xFFFFFFFF;
    const NSquashPackedFile& file = this->files[node.index];
    inode.AddLe(file.start);
    inode.AddLe(node.item->size);
    inode.AddLe(file.sparseSize);
    inode.AddLe(quint32{ 1 }); // number of names
    inode.AddLe(file.fragment);
    inode.AddLe(file.fragmentOffset);
    inode.AddLe(NO_ATTRIBUTES);
    for(const quint32 size : file.blockSizes)
    {
        inode.AddLe(size);
    }
}

void NSquashTables::AddFolder(const NPackNode& node, NByteBuilder& inode)
{
    constexpr quint32 NO_ATTRIBUTES = 0xFFFFFFFF;
    constexpr size_t MAX_GROUP = 256;
    constexpr qsizetype MAX_NAME_SIZE = 256;
    const quint32 blockPos = this->folders.GetBlockPos();
    const quint16 offset = this->folders.GetOffset();
    quint32 size = 0;
    quint32 linkCount = 2;
    // Names are in groups whose inodes are close together.
    size_t start = 0;
    while(start < node.children.size())
    {
        const NPackNode& first = *node.children[start];
        const quint32 firstNumber = this->numbers[first.index];
        const quint32 block = this->places[first.index].block;
        NByteBuilder entries;
        size_t end = start;
        while(end < node.children.size() && end - start < MAX_GROUP)
        {
            const NPackNode& child = *node.children[end];
            const NPlace& place = this->places[child.index];
            const qint64 distance = qint64{ this->numbers[child.index] } - firstNumber;
            if(place.block != block || distance > std::numeric_limits<qint16>::max() || distance < std::numeric_limits<qint16>::min())
            {
                break;
            }
            const QByteArray name = child.name.toUtf8();
            if(name.size() > MAX_NAME_SIZE)
            {
                ThrowUnsupported(child.item->path);
            }
            entries.AddLe(place.offset);
            entries.AddLe(static_cast<quint16>(distance));
            entries.AddLe(place.type);
            entries.AddLe(static_cast<quint16>(name.size() - 1));
            entries.AddBytes(name);
            linkCount += child.IsDirectory() ? 1 : 0;
            end++;
        }
        NByteBuilder group;
        group.AddLe(static_cast<quint32>(end - start) - 1);
        group.AddLe(block);
        group.AddLe(firstNumber);
        group.AddBytes(entries.GetBytes());
        this->folders.Add(group.GetBytes());
        size += static_cast<quint32>(group.GetBytes().size());
        start = end;
    }
    inode.AddLe(linkCount);
    inode.AddLe(size + EMPTY_FOLDER_SIZE);
    inode.AddLe(blockPos);
    inode.AddLe(node.parent ? this->numbers[node.parent->index] : this->lastNumber + 1);
    inode.AddLe(quint16{ 0 }); // no index
    inode.AddLe(offset);
    inode.AddLe(NO_ATTRIBUTES);
}

}
