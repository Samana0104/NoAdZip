#include "NCramfsWriter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NCrc32.h"
#include "NPackTree.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t PAGE_BYTES = 4096;
constexpr quint32 HEADER_SIZE = 64;
constexpr quint32 INODE_SIZE = 12;
constexpr quint32 ALIGNMENT = 4;
constexpr quint64 MAX_FILE_SIZE = (1U << 24) - 1;
constexpr quint64 MAX_IMAGE_SIZE = 256 * 1024 * 1024; // The places of files have 26 bits, and count in steps of 4.

quint32 GetPaddedNameSize(const NPackNode& node)
{
    return (static_cast<quint32>(node.name.toUtf8().size()) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

// The size of the list of a folder
quint32 GetListSize(const NPackNode& folder)
{
    quint32 size = 0;
    for(const NPackNode* child : folder.children)
    {
        size += INODE_SIZE + GetPaddedNameSize(*child);
    }
    return size;
}

void AddInode(NByteBuilder& builder, const NPackNode& node, quint32 size, quint32 offset)
{
    constexpr quint16 FILE_MODE = 0100644;
    constexpr quint16 PROGRAM_MODE = 0100755;
    constexpr quint16 FOLDER_MODE = 0040755;
    constexpr quint16 LINK_MODE = 0120777;
    const quint16 mode = node.IsDirectory() ? FOLDER_MODE : node.item->IsLink()   ? LINK_MODE
                                                        : node.item->isExecutable ? PROGRAM_MODE
                                                                                  : FILE_MODE;
    builder.AddLe(mode);
    builder.AddLe(quint16{ 0 }); // owner
    builder.AddLe(size);         // and the group in the highest byte
    builder.AddLe(GetPaddedNameSize(node) / ALIGNMENT | offset / ALIGNMENT << 6);
}

}

QStringList NCramfsWriter::GetSuffixes() const
{
    return { QStringLiteral("cramfs"), QStringLiteral("cram") };
}

bool NCramfsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NCramfsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 MAGIC = 0x28CD3D45;
    constexpr quint32 FLAG_VERSION_2 = 1;
    constexpr quint32 FLAG_SORTED = 2;
    constexpr size_t CRC_POS = 32;
    constexpr qsizetype MAX_NAME_SIZE = 252;
    const NPackTree tree(job.items);

    // First all lists of folders, then the data
    std::vector<quint32> offsets(tree.GetNodes().size());
    quint32 blockCount = 0;
    quint64 listEnd = HEADER_SIZE + INODE_SIZE;
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(node->name.toUtf8().size() > MAX_NAME_SIZE)
        {
            ThrowUnsupported(node->item->path);
        }
        if(node->IsDirectory() && !node->children.empty())
        {
            offsets[node->index] = static_cast<quint32>(listEnd);
            listEnd += GetListSize(*node);
        }
        if(listEnd > MAX_IMAGE_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    std::vector<quint8> data;
    size_t pointer = 0; // where the end of the next page is stored
    const auto pack = [level = job.level](std::span<const quint8> page)
    {
        const std::vector<quint8> packed = NZlibEncoder::Pack(page, level);
        return packed;
    };
    const auto use = [&data, &pointer, listEnd](std::span<const quint8> page, std::vector<quint8>& packed)
    {
        // Pages cannot be stored, so a page that got larger is packed again.
        const std::vector<quint8> larger = packed.empty() ? NZlibEncoder::Pack(page, NPackLevel::FAST) : std::vector<quint8>();
        data.insert(data.end(), packed.begin(), packed.end());
        data.insert(data.end(), larger.begin(), larger.end());
        qToLittleEndian(static_cast<quint32>(listEnd + data.size()), data.data() + pointer);
        pointer += sizeof(quint32);
    };
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        const quint64 size = node->IsDirectory() ? 0 : NPackInput::GetSize(*node->item);
        if(size > MAX_FILE_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        if(size == 0)
        {
            continue;
        }
        const size_t pageCount = static_cast<size_t>((size + PAGE_BYTES - 1) / PAGE_BYTES);
        blockCount += static_cast<quint32>(pageCount);
        pool.AddStep([&data, &pointer, &offset = offsets[node->index], listEnd, pageCount]
                     {
                         data.resize((data.size() + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
                         if(listEnd + data.size() > MAX_IMAGE_SIZE)
                         {
                             throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                         }
                         offset = static_cast<quint32>(listEnd + data.size());
                         pointer = data.size();
                         data.resize(data.size() + pageCount * sizeof(quint32));
                     });
        const NSourcePtr source = input.Open(*node->item);
        NChunkPacker::Add(*source, PAGE_BYTES, &input.GetMonitor(), pack, use, pool);
    }
    pool.Finish();

    NByteBuilder image;
    const quint32 imageSize = static_cast<quint32>((listEnd + data.size() + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES);
    image.AddLe(MAGIC);
    image.AddLe(imageSize);
    image.AddLe(FLAG_VERSION_2 | FLAG_SORTED);
    image.AddLe(quint32{ 0 });
    image.AddBytes(QByteArrayLiteral("Compressed ROMFS"));
    image.AddLe(quint32{ 0 }); // the checksum comes here
    image.AddLe(quint32{ 0 }); // edition
    image.AddLe(blockCount);
    image.AddLe(static_cast<quint32>(tree.GetNodes().size()));
    image.AddBytes(QByteArrayLiteral("Compressed\0\0\0\0\0\0")); // name of the volume
    AddInode(image, tree.GetRoot(), GetListSize(tree.GetRoot()), offsets[0]);
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        for(const NPackNode* child : node->children)
        {
            const quint32 size = child->IsDirectory() ? GetListSize(*child) : static_cast<quint32>(NPackInput::GetSize(*child->item));
            AddInode(image, *child, size, offsets[child->index]);
            image.AddBytes(child->name.toUtf8());
            image.Pad(ALIGNMENT);
        }
    }
    image.AddBytes(data);
    image.Pad(PAGE_BYTES);
    std::vector<quint8> bytes = image.GetBytes();
    qToLittleEndian(NCrc32::Update(0, bytes.data(), bytes.size()), bytes.data() + CRC_POS);
    out.Write(bytes);
}

}
