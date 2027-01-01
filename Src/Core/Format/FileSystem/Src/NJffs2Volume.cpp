#include "NJffs2Volume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockUnpacker.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NNameDecoder.h"
#include "NPieceSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 MAGIC = 0x1985;
constexpr quint16 NAME_NODE = 0xE001;
constexpr quint16 DATA_NODE = 0xE002;
constexpr quint16 IS_VALID = 0x2000; // cleared when a node is replaced
constexpr qsizetype HEADER_SIZE = 12;
constexpr qsizetype NAME_HEADER = 40;
constexpr qsizetype DATA_HEADER = 68;
constexpr quint8 ZEROS = 1; // a method. Such a node can be very large.
constexpr quint32 ROOT = 1;
constexpr quint32 MAX_NODE = 1024 * 1024;

// The CRC of the Linux kernel, without inversions
[[nodiscard]] quint32 GetCrc(const char* data, size_t size)
{
    return ~NCrc32::Update(~0U, reinterpret_cast<const quint8*>(data), size);
}

// Repeats what came after the last place of the same byte.
[[nodiscard]] std::vector<quint8> UnpackRepeats(std::span<const quint8> packed, size_t size)
{
    std::array<size_t, 256> places{};
    std::vector<quint8> data;
    data.reserve(size);
    for(size_t pos = 0; pos + 1 < packed.size() && data.size() < size; pos += 2)
    {
        const quint8 value = packed[pos];
        const size_t count = packed[pos + 1];
        data.push_back(value);
        size_t from = places[value];
        places[value] = data.size();
        for(size_t index = 0; index < count && data.size() < size; index++)
        {
            data.push_back(data[from++]);
        }
    }
    return data;
}

}

NJffs2Volume::NJffs2Volume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    this->isBigEndian = this->file->ReadBlock(0, 1).at(0) == static_cast<char>(MAGIC >> 8);
    Scan();
    for(std::vector<NDataNode>& nodes : this->inodes)
    {
        std::ranges::stable_sort(nodes, {}, &NDataNode::version);
    }
    for(std::vector<NNameNode>& list : this->names)
    {
        // Only the newest node of each name counts.
        std::ranges::stable_sort(list, [](const NNameNode& left, const NNameNode& right)
                                 {
                                     return left.name != right.name ? left.name < right.name : left.version > right.version;
                                 });
        const auto last = std::ranges::unique(list, {}, &NNameNode::name);
        list.erase(last.begin(), last.end());
        std::erase_if(list, [](const NNameNode& node)
                      {
                          return node.id == 0;
                      });
        for(const NNameNode& node : list)
        {
            this->linkCounts[node.id]++;
        }
    }
}

bool NJffs2Volume::IsMatch(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, static_cast<size_t>(HEADER_SIZE));
    if(head.size() < HEADER_SIZE)
    {
        return false;
    }
    const quint32 littleCrc = qFromLittleEndian<quint32>(head.constData() + 8);
    const quint32 bigCrc = qFromBigEndian<quint32>(head.constData() + 8);
    const quint32 crc = GetCrc(head.constData(), 8);
    const bool isLittle = qFromLittleEndian<quint16>(head.constData()) == MAGIC && (crc == littleCrc || IS_FUZZING);
    const bool isBig = qFromBigEndian<quint16>(head.constData()) == MAGIC && (crc == bigCrc || IS_FUZZING);
    return isLittle || isBig;
}

quint16 NJffs2Volume::Read16(const QByteArray& data, qsizetype position) const
{
    const char* const place = data.constData() + position;
    return this->isBigEndian ? qFromBigEndian<quint16>(place) : qFromLittleEndian<quint16>(place);
}

quint32 NJffs2Volume::Read32(const QByteArray& data, qsizetype position) const
{
    const char* const place = data.constData() + position;
    return this->isBigEndian ? qFromBigEndian<quint32>(place) : qFromLittleEndian<quint32>(place);
}

void NJffs2Volume::Scan()
{
    constexpr quint64 CHUNK_SIZE = 4ULL * 1024 * 1024;
    constexpr quint64 ALIGNMENT = 4;
    constexpr qsizetype MAX_NAME = 255;
    const quint64 size = this->file->GetSize();
    QByteArray chunk;
    quint64 chunkStart = 0;
    quint64 position = 0;
    while(position + HEADER_SIZE <= size)
    {
        if(chunk.isEmpty() || position + DATA_HEADER + MAX_NAME > chunkStart + static_cast<quint64>(chunk.size()))
        {
            const bool isAtEnd = chunkStart + static_cast<quint64>(chunk.size()) == size && !chunk.isEmpty();
            if(!isAtEnd)
            {
                chunkStart = position;
                chunk = this->file->Peek(position, CHUNK_SIZE);
            }
        }
        const qsizetype place = static_cast<qsizetype>(position - chunkStart);
        if(Read16(chunk, place) != MAGIC)
        {
            position += ALIGNMENT; // empty space or the rest of a broken node
            continue;
        }
        const quint16 type = Read16(chunk, place + 2);
        const quint32 nodeSize = Read32(chunk, place + 4);
        const bool isValid = GetCrc(chunk.constData() + place, 8) == Read32(chunk, place + 8) || (type & IS_VALID) == 0 || IS_FUZZING;
        if(!isValid || nodeSize < HEADER_SIZE || nodeSize > size - position)
        {
            position += ALIGNMENT;
            continue;
        }
        if(type == NAME_NODE || type == DATA_NODE)
        {
            const qsizetype headSize = std::min<qsizetype>(nodeSize, DATA_HEADER + MAX_NAME);
            AddNode(chunk.mid(place, headSize), type, position);
        }
        position += (nodeSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }
}

void NJffs2Volume::AddNode(const QByteArray& node, quint16 type, quint64 offset)
{
    constexpr size_t NAME_CHECKED = 32;
    constexpr size_t DATA_CHECKED = 60;
    if(type == NAME_NODE)
    {
        const quint8 nameSize = node.size() < NAME_HEADER ? 0 : static_cast<quint8>(node.at(28));
        if(nameSize == 0 || node.size() < NAME_HEADER + nameSize || (GetCrc(node.constData(), NAME_CHECKED) != Read32(node, 32) && !IS_FUZZING))
        {
            return; // writing it was interrupted
        }
        NNameNode item;
        item.version = Read32(node, 16);
        item.id = Read32(node, 20);
        item.name = node.sliced(NAME_HEADER, nameSize);
        this->names[Read32(node, 12)].push_back(std::move(item));
        return;
    }
    if(node.size() < DATA_HEADER || (GetCrc(node.constData(), DATA_CHECKED) != Read32(node, 64) && !IS_FUZZING))
    {
        return;
    }
    NDataNode item;
    item.version = Read32(node, 16);
    item.mode = Read32(node, 20);
    item.fileSize = Read32(node, 28);
    item.seconds = Read32(node, 36);
    item.position = Read32(node, 44);
    item.packedSize = Read32(node, 48);
    item.size = Read32(node, 52);
    item.method = static_cast<quint8>(node.at(56));
    item.checksum = Read32(node, 60);
    item.offset = offset + DATA_HEADER;
    this->inodes[Read32(node, 12)].push_back(item);
}

quint64 NJffs2Volume::GetRoot() const
{
    return ROOT;
}

std::optional<NVolume::NNode> NJffs2Volume::ReadNode(quint64 id)
{
    const auto inode = this->inodes.constFind(static_cast<quint32>(id));
    if(inode == this->inodes.cend())
    {
        ThrowDamaged();
    }
    const NDataNode& newest = inode->back();
    std::optional<NNode> node = MakeNode(newest.mode, newest.fileSize, newest.seconds, this->linkCounts.value(static_cast<quint32>(id)));
    return node;
}

std::vector<NVolume::NName> NJffs2Volume::ReadNames(quint64 id)
{
    std::vector<NName> result;
    for(const NNameNode& node : this->names.value(static_cast<quint32>(id)))
    {
        result.push_back({ node.id, NNameDecoder::Decode(node.name) });
    }
    return result;
}

NSourcePtr NJffs2Volume::OpenData(quint64 id) const
{
    struct NPart
    {
        quint64 end = 0;
        const NDataNode* node = nullptr;
    };
    const auto inode = this->inodes.constFind(static_cast<quint32>(id));
    std::map<quint64, NPart> parts; // by their place in the file
    const auto split = [&parts](quint64 position)
    {
        auto next = parts.upper_bound(position);
        if(next != parts.begin())
        {
            const auto current = std::prev(next);
            if(current->first < position && current->second.end > position)
            {
                parts.emplace_hint(next, position, current->second);
                current->second.end = position;
            }
        }
    };
    const auto erase = [&parts, &split](quint64 start, quint64 end)
    {
        split(start);
        split(end);
        parts.erase(parts.lower_bound(start), parts.lower_bound(end));
    };
    for(const NDataNode& node : *inode)
    {
        erase(node.fileSize, std::numeric_limits<quint64>::max()); // the file got shorter
        const quint64 end = std::min<quint64>(quint64{ node.position } + node.size, node.fileSize);
        if(node.position < end)
        {
            erase(node.position, end);
            parts.emplace(node.position, NPart{ end, &node });
        }
    }

    const auto nodes = std::make_shared<std::vector<std::pair<const NDataNode*, size_t>>>(); // and where a piece starts in it
    std::vector<NFilePiece> pieces;
    quint64 position = 0;
    for(const auto& [start, part] : parts)
    {
        if(start > position)
        {
            pieces.push_back({ start - position, std::nullopt, false });
            nodes->emplace_back(nullptr, 0);
        }
        pieces.push_back({ part.end - start, std::nullopt, part.node->method != ZEROS });
        nodes->emplace_back(part.node, static_cast<size_t>(start - part.node->position));
        position = part.end;
    }
    const auto sizes = std::make_shared<std::vector<size_t>>();
    for(const NFilePiece& piece : pieces)
    {
        sizes->push_back(static_cast<size_t>(piece.size));
    }
    pieces.push_back({ inode->back().fileSize - position, std::nullopt, false });
    NSourcePtr source = NPieceSource::Open(this->file, std::move(pieces), [this, nodes, sizes](size_t index)
                                           {
                                               const auto [node, start] = nodes->at(index);
                                               std::vector<quint8> block = Unpack(*node, start, sizes->at(index));
                                               return block;
                                           });
    return source;
}

std::vector<quint8> NJffs2Volume::Unpack(const NDataNode& node, size_t start, size_t size) const
{
    constexpr quint8 STORED = 0;
    constexpr quint8 REPEATS = 2;
    constexpr quint8 ZLIB = 6;
    constexpr quint8 LZO = 7;
    if(node.size > MAX_NODE || node.packedSize > MAX_NODE)
    {
        ThrowDamaged();
    }
    const QByteArray packed = this->file->ReadBlock(node.offset, node.packedSize);
    const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    if(GetCrc(packed.constData(), bytes.size()) != node.checksum && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    std::vector<quint8> data;
    switch(node.method)
    {
    case STORED:
        data.assign(bytes.begin(), bytes.end());
        break;
    case REPEATS:
        data = UnpackRepeats(bytes, node.size);
        break;
    case ZLIB:
        data = NBlockUnpacker::Unpack(NBlockMethod::ZLIB, bytes, node.size);
        break;
    case LZO:
        data = NBlockUnpacker::Unpack(NBlockMethod::LZO, bytes, node.size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("JFFS2 %1").arg(node.method));
    }
    if(data.size() < start + size)
    {
        ThrowDamaged();
    }
    data.erase(data.begin(), data.begin() + static_cast<ptrdiff_t>(start));
    data.resize(size);
    return data;
}

}
