#include "NJffs2Builder.h"

#include "NArchiveError.h"
#include "NBlockCompressor.h"
#include "NChunkPacker.h"
#include "NFlashLayout.h"
#include "NMemorySource.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 MAGIC = 0x1985;
constexpr quint16 NAME_NODE = 0xE001;
constexpr quint16 DATA_NODE = 0xE002;
constexpr quint16 EMPTY_NODE = 0x2003; // at the start of each block that was erased completely
constexpr size_t HEADER_SIZE = 12;
constexpr size_t ALIGNMENT = 4;
constexpr size_t PIECE_SIZE = 4096;

struct NMethod
{
    QLatin1String name;
    NBlockMethod method;
    quint8 number; // in the image
};

constexpr std::array METHODS{
    NMethod{ QLatin1String("zlib"), NBlockMethod::ZLIB, 6 },
    NMethod{ QLatin1String("lzo"), NBlockMethod::LZO, 7 },
    NMethod{ QLatin1String("none"), NBlockMethod::STORED, 0 },
};

[[nodiscard]] quint32 GetNumber(const NPackNode& node)
{
    return static_cast<quint32>(node.index + 1);
}

[[nodiscard]] quint32 GetTime(const NPackNode& node)
{
    return static_cast<quint32>(NUnixNode::GetTime(node));
}

void SetNumber(NByteBuilder& node, size_t place, quint32 value)
{
    std::array<quint8, sizeof(quint32)> bytes;
    qToLittleEndian(value, bytes.data());
    node.SetBytes(place, bytes);
}

// The size and the sum come later.
void AddHeader(NByteBuilder& node, quint16 type)
{
    node.AddLe(MAGIC);
    node.AddLe(type);
    node.AddLe(quint32{ 0 });
    node.AddLe(quint32{ 0 });
}

void SetHeader(NByteBuilder& node, size_t size)
{
    constexpr size_t SIZE_PLACE = 4;
    constexpr size_t SUM_PLACE = 8;
    SetNumber(node, SIZE_PLACE, static_cast<quint32>(size));
    SetNumber(node, SUM_PLACE, NFlashLayout::GetSum(std::span(node.GetBytes()).first(SUM_PLACE), 0));
}

}

NJffs2Builder::NJffs2Builder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : input(input)
    , out(out)
    , tree(job.items)
    , level(job.level)
    , eraseSize(NFlashLayout::ReadEraseSize(job))
    , versions(tree.GetNodes().size())
{
    const auto found = std::ranges::find(METHODS, job.values.value(QStringLiteral("method")), &NMethod::name);
    const NMethod& chosen = found != METHODS.end() ? *found : METHODS.front();
    this->method = chosen.method;
    this->methodNumber = chosen.number;
}

QStringList NJffs2Builder::GetMethods()
{
    QStringList names;
    for(const NMethod& item : METHODS)
    {
        names.push_back(item.name);
    }
    return names;
}

void NJffs2Builder::Write()
{
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        pool.AddStep([this, item = node.get()]
                     {
                         AddName(*item);
                     });
        QByteArray data;
        if(node->item && node->item->IsLink())
        {
            data = node->item->linkTarget.toUtf8();
        }
        const bool isFile = !node->IsDirectory() && !node->item->IsLink();
        const NSourcePtr source = isFile ? this->input.Open(*node->item) : std::make_unique<NMemorySource>(data);
        AddContent(*node, *source, pool);
    }
    pool.Finish();
    const quint64 used = this->out.GetPos() % this->eraseSize;
    NFlashLayout::WriteEmpty(this->out, used > 0 ? this->eraseSize - used : 0);
}

void NJffs2Builder::AddName(const NPackNode& node)
{
    constexpr quint8 KIND_FOLDER = 4;
    constexpr quint8 KIND_FILE = 8;
    constexpr quint8 KIND_LINK = 10;
    constexpr qsizetype MAX_NAME_SIZE = 254;
    constexpr size_t CHECKED = 32;
    if(!node.parent)
    {
        return; // the top folder has no name
    }
    const QByteArray name = NUnixNode::GetName(node, MAX_NAME_SIZE);
    NByteBuilder out;
    AddHeader(out, NAME_NODE);
    out.AddLe(GetNumber(*node.parent));
    out.AddLe(++this->versions[node.parent->index]);
    out.AddLe(GetNumber(node));
    out.AddLe(GetTime(node));
    out.AddU8(static_cast<quint8>(name.size()));
    out.AddU8(node.IsDirectory() ? KIND_FOLDER : node.item->IsLink() ? KIND_LINK
                                                                     : KIND_FILE);
    out.AddLe(quint16{ 0 });
    out.AddLe(quint32{ 0 }); // sum of this node
    out.AddLe(NFlashLayout::GetSum(std::span(reinterpret_cast<const quint8*>(name.constData()), static_cast<size_t>(name.size())), 0));
    out.AddBytes(name);
    AddNode(out, CHECKED, CHECKED);
}

void NJffs2Builder::AddContent(const NPackNode& node, NByteSource& source, NOrderedPool& pool)
{
    const NPackItem* const item = node.item;
    const quint64 size = NUnixNode::GetDataSize(node);
    if(size > std::numeric_limits<qint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const auto piece = std::make_shared<NPiece>();
    piece->number = GetNumber(node);
    piece->fileSize = static_cast<quint32>(size);
    piece->time = GetTime(node);
    piece->mode = NUnixNode::GetMode(node);
    if(size == 0)
    {
        pool.AddStep([this, piece]
                     {
                         piece->version++;
                         AddPiece(*piece, {}, {});
                     });
        return;
    }
    const bool canPack = this->method != NBlockMethod::STORED && !item->IsLink();
    const NChunkPacker::NPack pack = [this, canPack](std::span<const quint8> data)
    {
        return canPack ? NBlockCompressor::Pack(this->method, data, this->level) : std::vector<quint8>();
    };
    NChunkPacker::Add(source, PIECE_SIZE, item->IsLink() ? nullptr : &this->input.GetMonitor(), pack, [this, piece](std::span<const quint8> data, const std::vector<quint8>& packed)
                      {
                          if(!data.empty())
                          {
                              piece->version++;
                              AddPiece(*piece, data, packed);
                              piece->offset += static_cast<quint32>(data.size());
                          }
                      },
                      pool);
}

void NJffs2Builder::AddPiece(const NPiece& piece, std::span<const quint8> data, std::span<const quint8> packed)
{
    constexpr size_t CHECKED = 60;
    constexpr size_t SUM_PLACE = 64;
    const std::span<const quint8> stored = packed.empty() ? data : packed;
    NByteBuilder out;
    AddHeader(out, DATA_NODE);
    out.AddLe(piece.number);
    out.AddLe(piece.version);
    out.AddLe(piece.mode);
    out.AddLe(quint32{ 0 }); // owner and group
    out.AddLe(piece.fileSize);
    out.AddLe(piece.time);
    out.AddLe(piece.time);
    out.AddLe(piece.time);
    out.AddLe(piece.offset);
    out.AddLe(static_cast<quint32>(stored.size()));
    out.AddLe(static_cast<quint32>(data.size()));
    out.AddU8(packed.empty() ? 0 : this->methodNumber);
    out.AddU8(0);
    out.AddLe(quint16{ 0 });
    out.AddLe(NFlashLayout::GetSum(stored, 0));
    out.AddLe(quint32{ 0 }); // sum of this node
    out.AddBytes(stored);
    AddNode(out, CHECKED, SUM_PLACE);
}

void NJffs2Builder::AddNode(NByteBuilder& node, size_t checked, size_t sumPlace)
{
    const size_t size = node.GetBytes().size();
    SetHeader(node, size);
    SetNumber(node, sumPlace, NFlashLayout::GetSum(std::span(node.GetBytes()).first(checked), 0));
    node.Pad(ALIGNMENT);
    const quint64 used = this->out.GetPos() % this->eraseSize;
    if(used > 0 && used + node.GetBytes().size() > this->eraseSize)
    {
        NFlashLayout::WriteEmpty(this->out, this->eraseSize - used);
    }
    if(this->out.GetPos() % this->eraseSize == 0)
    {
        NByteBuilder mark;
        AddHeader(mark, EMPTY_NODE);
        SetHeader(mark, HEADER_SIZE);
        this->out.Write(mark.GetBytes());
    }
    this->out.Write(node.GetBytes());
}

}
