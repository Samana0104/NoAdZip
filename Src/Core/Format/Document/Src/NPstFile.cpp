#include "NPstFile.h"

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NPstCipher.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 8;
constexpr quint64 KIND_MASK = 0x1F;
constexpr quint64 FIRST_BIT = 1; // of block numbers. Not part of the number.
constexpr quint64 LIST_BIT = 2;  // of block numbers. The block is a list, which is not scrambled.
constexpr quint16 FIRST_WIDE_VERSION = 0x15;
constexpr quint16 LARGE_PAGE_VERSION = 0x24;

// The sum starts with 0 and is not inverted.
quint32 GetSum(const QByteArray& data)
{
    const quint32 sum = ~NCrc32::Update(~quint32{ 0 }, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    return sum;
}

}

bool NPstFile::IsMatch(const NFileReader& file)
{
    constexpr size_t HEAD_SIZE = 12;
    constexpr qsizetype CLIENT_POS = 8;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const QByteArray client = head.mid(CLIENT_POS, 2);
    return head.size() == static_cast<qsizetype>(HEAD_SIZE) && head.startsWith("!BDN") && (client == "SM" || client == "SO");
}

quint32 NPstFile::GetKind(quint32 node)
{
    return node & KIND_MASK;
}

NPstFile::NPstFile(NFileReaderPtr file)
    : file(std::move(file))
{
    constexpr quint64 HEAD_SIZE = 564;
    constexpr quint64 VERSION_POS = 10;
    constexpr quint64 WIDE_TREE_POS = 216;
    constexpr quint64 WIDE_CIPHER_POS = 513;
    constexpr quint64 TREE_POS = 184;
    constexpr quint64 CIPHER_POS = 461;
    constexpr quint64 MIN_PAGE = 512;
    constexpr quint8 NODE_PAGE = 0x81;
    constexpr quint8 BLOCK_PAGE = 0x80;
    NByteParser head(this->file->ReadBlock(0, HEAD_SIZE));
    head.Seek(VERSION_POS);
    const quint16 version = head.ReadLe16();
    this->isWide = version >= FIRST_WIDE_VERSION;
    this->hasLargePages = version >= LARGE_PAGE_VERSION;
    head.Seek(this->isWide ? WIDE_CIPHER_POS : CIPHER_POS);
    const quint8 method = head.ReadU8();
    if(method > static_cast<quint8>(NCipher::KEY))
    {
        ThrowUnsupported(QStringLiteral("Windows Information Protection"));
    }
    this->cipher = static_cast<NCipher>(method);
    head.Seek(this->isWide ? WIDE_TREE_POS : TREE_POS);
    const quint64 numberSize = this->isWide ? sizeof(quint64) : sizeof(quint32);
    head.Skip(numberSize);
    const quint64 nodeTree = ReadNumber(head);
    head.Skip(numberSize);
    const quint64 blockTree = ReadNumber(head);

    quint64 pagesLeft = this->file->GetSize() / MIN_PAGE;
    ReadTree(blockTree, BLOCK_PAGE, 0, pagesLeft, [this](NByteParser& item)
             {
                 NBlock block;
                 const quint64 number = ReadNumber(item);
                 block.offset = ReadNumber(item);
                 block.size = item.ReadLe16();
                 block.fullSize = this->hasLargePages ? item.ReadLe16() : block.size;
                 this->blocks.insert(number & ~FIRST_BIT, block);
             });
    ReadTree(nodeTree, NODE_PAGE, 0, pagesLeft, [this](NByteParser& item)
             {
                 NNode node;
                 const quint32 number = static_cast<quint32>(ReadNumber(item));
                 node.data = ReadNumber(item);
                 node.inner = ReadNumber(item);
                 node.parent = item.ReadLe32();
                 this->nodes.insert(number, node);
             });
}

const NPstFile::NNodes& NPstFile::GetNodes() const
{
    return this->nodes;
}

bool NPstFile::HasLargePages() const
{
    return this->hasLargePages;
}

quint64 NPstFile::ReadNumber(NByteParser& parser) const
{
    const quint64 number = this->isWide ? parser.ReadLe64() : parser.ReadLe32();
    return number;
}

void NPstFile::ReadTree(quint64 offset, quint8 kind, int depth, quint64& pagesLeft, const NOnItem& onItem) const
{
    struct NLayout
    {
        quint64 pageSize = 0;
        quint64 countPos = 0;
        quint64 kindPos = 0;
    };
    constexpr NLayout SMALL{ 512, 496, 500 };
    constexpr NLayout WIDE{ 512, 488, 496 };
    constexpr NLayout LARGE{ 4096, 4056, 4072 };
    const NLayout& layout = this->hasLargePages ? LARGE : this->isWide ? WIDE
                                                                       : SMALL;
    if(depth > MAX_DEPTH || pagesLeft == 0)
    {
        ThrowDamaged();
    }
    pagesLeft--;
    const QByteArray page = this->file->ReadBlock(offset, layout.pageSize);
    NByteParser parser(page);
    parser.Seek(layout.countPos);
    const quint32 count = this->hasLargePages ? parser.ReadLe16() : parser.ReadU8();
    parser.Skip(this->hasLargePages ? sizeof(quint16) : sizeof(quint8)); // the most items that fit
    const quint8 itemSize = parser.ReadU8();
    const quint8 level = parser.ReadU8();
    parser.Seek(layout.kindPos);
    if(parser.ReadU8() != kind || itemSize == 0 || count * quint64{ itemSize } > layout.countPos)
    {
        ThrowDamaged();
    }
    for(quint32 index = 0; index < count; index++)
    {
        NByteParser item(page.mid(static_cast<qsizetype>(index) * itemSize, itemSize));
        if(level == 0)
        {
            onItem(item);
        }
        else
        {
            item.Skip(2 * (this->isWide ? sizeof(quint64) : sizeof(quint32))); // first number in the page, number of the page
            const quint64 next = ReadNumber(item);
            ReadTree(next, kind, depth + 1, pagesLeft, onItem);
        }
    }
}

QByteArray NPstFile::ReadBlock(quint64 number) const
{
    constexpr quint64 WIDE_TAIL = 16;
    constexpr quint64 LARGE_TAIL = 24;
    constexpr quint64 SMALL_TAIL = 12;
    constexpr quint64 ALIGNMENT = 64;
    constexpr quint64 LARGE_ALIGNMENT = 512;
    const auto found = this->blocks.constFind(number & ~FIRST_BIT);
    if(found == this->blocks.constEnd())
    {
        ThrowDamaged();
    }
    QByteArray data = this->file->ReadBlock(found->offset, found->size);

    const quint64 tailSize = this->hasLargePages ? LARGE_TAIL : this->isWide ? WIDE_TAIL
                                                                             : SMALL_TAIL;
    const quint64 alignment = this->hasLargePages ? LARGE_ALIGNMENT : ALIGNMENT;
    const quint64 stored = (found->size + tailSize + alignment - 1) / alignment * alignment;
    NByteParser tail(this->file->ReadBlock(found->offset + stored - tailSize, tailSize));
    tail.Skip(sizeof(quint16) + sizeof(quint16)); // size, signature
    tail.Skip(this->isWide ? 0 : sizeof(quint32));
    if(tail.ReadLe32() != GetSum(data) && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }

    if(found->size != found->fullSize)
    {
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(data));
        data = NGamePack::ReadAll(*source, found->fullSize);
    }
    if((number & LIST_BIT) == 0 && this->cipher == NCipher::TABLE)
    {
        NPstCipher::Decode(data);
    }
    else if((number & LIST_BIT) == 0 && this->cipher == NCipher::KEY)
    {
        NPstCipher::DecodeWithKey(data, static_cast<quint32>(number));
    }
    return data;
}

void NPstFile::AddPieces(quint64 number, int depth, quint64& sizeLeft, QList<QByteArray>& pieces) const
{
    constexpr quint8 DATA_LIST = 1;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const QByteArray data = ReadBlock(number);
    const quint64 size = static_cast<quint64>(data.size()) + 1; // empty pieces count too
    if(size > sizeLeft)
    {
        ThrowDamaged(); // the same block again and again
    }
    sizeLeft -= size;
    if((number & LIST_BIT) == 0)
    {
        pieces.push_back(data);
        return;
    }
    NByteParser list(data);
    if(list.ReadU8() != DATA_LIST)
    {
        ThrowDamaged();
    }
    list.Skip(sizeof(quint8)); // level
    const quint16 count = list.ReadLe16();
    list.Skip(sizeof(quint32)); // size of all
    for(quint16 index = 0; index < count; index++)
    {
        const quint64 next = ReadNumber(list);
        AddPieces(next, depth + 1, sizeLeft, pieces);
    }
}

QList<QByteArray> NPstFile::ReadPieces(const NNode& node) const
{
    constexpr quint64 MAX_RATIO = 64;                   // blocks can be packed
    constexpr quint64 MAX_SIZE = 2048ULL * 1024 * 1024; // Outlook allows less
    QList<QByteArray> pieces;
    if(node.data != 0)
    {
        quint64 sizeLeft = std::min(this->file->GetSize() * MAX_RATIO, MAX_SIZE);
        AddPieces(node.data, 0, sizeLeft, pieces);
    }
    return pieces;
}

QByteArray NPstFile::ReadData(const NNode& node) const
{
    const QList<QByteArray> pieces = ReadPieces(node);
    const QByteArray data = pieces.size() == 1 ? pieces.first() : pieces.join();
    return data;
}

void NPstFile::AddInnerNodes(quint64 number, int depth, NNodes& inner) const
{
    constexpr quint8 NODE_LIST = 2;
    constexpr qsizetype MAX_NODES = 1'000'000;
    if(depth > MAX_DEPTH || inner.size() > MAX_NODES)
    {
        ThrowDamaged();
    }
    NByteParser list(ReadBlock(number));
    if(list.ReadU8() != NODE_LIST)
    {
        ThrowDamaged();
    }
    const quint8 level = list.ReadU8();
    const quint16 count = list.ReadLe16();
    list.Skip(this->isWide ? sizeof(quint32) : 0);
    for(quint16 index = 0; index < count; index++)
    {
        const quint32 id = static_cast<quint32>(ReadNumber(list));
        const quint64 next = ReadNumber(list);
        if(level == 0)
        {
            inner.insert(id, { .data = next, .inner = ReadNumber(list) });
        }
        else
        {
            AddInnerNodes(next, depth + 1, inner);
        }
    }
}

NPstFile::NNodes NPstFile::ReadInnerNodes(const NNode& node) const
{
    NNodes inner;
    if(node.inner != 0)
    {
        AddInnerNodes(node.inner, 0, inner);
    }
    return inner;
}

}
