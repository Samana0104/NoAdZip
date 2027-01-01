#include "NZfsBuilder.h"

#include "NArchiveError.h"
#include "NChunkPacker.h"
#include "NDiskLayout.h"
#include "NFileWriter.h"
#include "NUnixNode.h"
#include "NZfsPoolBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t UNIT = 512;
constexpr size_t BLOCK_SIZE = NZfsStore::MAX_BLOCK;
constexpr size_t OBJECTS_BLOCK = 16384;

// The first objects of a dataset
[[maybe_unused]] constexpr quint64 MASTER = 1;
constexpr quint64 ATTRIBUTES = 2;
constexpr quint64 DELETED = 3;
constexpr quint64 ATTRIBUTE_KINDS = 4;
constexpr quint64 ATTRIBUTE_LAYOUTS = 5;
constexpr quint64 ROOT = 6;

// The attributes that are used here
constexpr quint16 READ_TIME = 0;
constexpr quint16 WRITE_TIME = 1;
constexpr quint16 CHANGE_TIME = 2;
constexpr quint16 MAKE_TIME = 3;
constexpr quint16 GENERATION = 4;
constexpr quint16 MODE = 5;
constexpr quint16 SIZE = 6;
constexpr quint16 PARENT = 7;
constexpr quint16 LINKS = 8;
constexpr quint16 FLAGS = 11;
constexpr quint16 USER = 12;
constexpr quint16 GROUP = 13;
constexpr quint16 RULE_COUNT = 16;
constexpr quint16 TARGET = 17;
constexpr quint16 RULES = 19;

struct NKind
{
    QLatin1StringView name;
    quint16 size; // 0 if it changes
    quint8 order; // how its bytes are swapped
};

// By the number of the attribute. Those that are not used have to be there too.
constexpr std::array KINDS{
    NKind{ QLatin1StringView("ZPL_ATIME"), 16, 0 },
    NKind{ QLatin1StringView("ZPL_MTIME"), 16, 0 },
    NKind{ QLatin1StringView("ZPL_CTIME"), 16, 0 },
    NKind{ QLatin1StringView("ZPL_CRTIME"), 16, 0 },
    NKind{ QLatin1StringView("ZPL_GEN"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_MODE"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_SIZE"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_PARENT"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_LINKS"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_XATTR"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_RDEV"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_FLAGS"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_UID"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_GID"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_PAD"), 32, 0 },
    NKind{ QLatin1StringView("ZPL_ZNODE_ACL"), 88, 3 },
    NKind{ QLatin1StringView("ZPL_DACL_COUNT"), 8, 0 },
    NKind{ QLatin1StringView("ZPL_SYMLINK"), 0, 3 },
    NKind{ QLatin1StringView("ZPL_SCANSTAMP"), 32, 3 },
    NKind{ QLatin1StringView("ZPL_DACL_ACES"), 0, 4 },
    NKind{ QLatin1StringView("ZPL_DXATTR"), 0, 3 },
    NKind{ QLatin1StringView("ZPL_PROJID"), 8, 0 },
};

constexpr std::array<quint16, 14> FILE_LAYOUT{ MODE, SIZE, GENERATION, USER, GROUP, PARENT, FLAGS, READ_TIME, WRITE_TIME, CHANGE_TIME, MAKE_TIME, LINKS, RULE_COUNT, RULES };
constexpr quint16 FILE_LAYOUT_NUMBER = 2;
constexpr quint16 LINK_LAYOUT_NUMBER = 3; // the same with the target
constexpr quint16 TARGET_LAYOUT_NUMBER = 4;

// The start of some attributes. sizes: of those that do not always have the same
[[nodiscard]] QByteArray MakeAttributeHeader(quint16 layout, std::initializer_list<qsizetype> sizes)
{
    constexpr quint32 MAGIC = 0x2F505A;
    constexpr unsigned SIZE_SHIFT = 10;
    constexpr size_t SIZE_UNIT = 8;
    constexpr size_t FIELDS_SIZE = 6;
    const size_t headerSize = (FIELDS_SIZE + sizes.size() * sizeof(quint16) + SIZE_UNIT - 1) / SIZE_UNIT * SIZE_UNIT;
    NByteBuilder out;
    out.AddLe(MAGIC);
    out.AddLe(static_cast<quint16>(layout | ((headerSize / SIZE_UNIT) << SIZE_SHIFT)));
    for(const qsizetype size : sizes)
    {
        out.AddLe(static_cast<quint16>(size));
    }
    out.Pad(SIZE_UNIT);
    return QByteArray(out.GetBytes());
}

[[nodiscard]] constexpr size_t AlignUp(size_t value, size_t unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] size_t GetBlockSize(quint64 fileSize)
{
    return fileSize > BLOCK_SIZE ? BLOCK_SIZE : std::max(UNIT, AlignUp(static_cast<size_t>(fileSize), UNIT));
}

[[nodiscard]] quint64 GetNumber(const NPackNode& node)
{
    return ROOT + node.index;
}

[[nodiscard]] QByteArray GetTarget(const NPackNode& node)
{
    return !node.IsDirectory() && node.item->IsLink() ? node.item->linkTarget.toUtf8() : QByteArray();
}

}

NZfsBuilder::NZfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : input(input)
    , out(out)
    , tree(job.items)
    , level(job.level)
    , wantedSize(NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)))
    , store(0, true, [&out](quint64 address, std::span<const quint8> data)
            {
                static const std::vector<quint8> ZEROS(NZfsPoolBuilder::DATA_START);
                while(out.GetPos() < NZfsPoolBuilder::DATA_START + address)
                {
                    out.Write(ZEROS.data(), static_cast<size_t>(std::min<quint64>(NZfsPoolBuilder::DATA_START + address - out.GetPos(), ZEROS.size())));
                }
                out.Write(data);
            })
    , contents(this->tree.GetNodes().size())
{
    constexpr std::array METHODS{ NMethod::LZ4, NMethod::ZSTD, NMethod::ZLIB, NMethod::STORED };
    const qsizetype index = GetMethods().indexOf(job.values.value(QStringLiteral("method")));
    this->method = METHODS[static_cast<size_t>(std::max<qsizetype>(index, 0))];
}

QStringList NZfsBuilder::GetMethods()
{
    return { QStringLiteral("lz4"), QStringLiteral("zstd"), QStringLiteral("zlib"), QStringLiteral("none") };
}

void NZfsBuilder::Write()
{
    WriteFiles();
    WriteFolders();
    const NPointer pointer = WriteObjects();
    NZfsPoolBuilder(this->out, this->store, pointer, this->method, this->wantedSize).Write();
}

// The last block of a file is filled with zeros, so it is always packed.
NZfsBuilder::NMethod NZfsBuilder::GetMethod(size_t size, size_t blockSize) const
{
    return this->method == NMethod::STORED && AlignUp(size, UNIT) < blockSize ? NMethod::LZ4 : this->method;
}

std::vector<quint8> NZfsBuilder::Pack(std::span<const quint8> data, size_t blockSize) const
{
    std::vector<quint8> block(data.begin(), data.end());
    block.resize(blockSize);
    std::vector<quint8> packed = NZfsStore::Pack(GetMethod(data.size(), blockSize), block, this->level);
    return packed;
}

void NZfsBuilder::WriteFiles()
{
    const NPackMonitor& monitor = this->input.GetMonitor();
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory() || node->item->IsLink() || node->item->size == 0)
        {
            continue;
        }
        const NSourcePtr source = this->input.Open(*node->item);
        const size_t blockSize = GetBlockSize(node->item->size);
        NChunkPacker::Add(*source, BLOCK_SIZE, &monitor, [this, blockSize](std::span<const quint8> data)
                          {
                              std::vector<quint8> packed = Pack(data, blockSize);
                              return packed;
                          },
                          [this, item = node.get()](std::span<const quint8> data, const std::vector<quint8>& packed)
                          {
                              AddBlock(*item, data, packed);
                          },
                          pool);
    }
    pool.Finish();
    FinishFile();
}

void NZfsBuilder::AddBlock(const NPackNode& node, std::span<const quint8> data, const std::vector<quint8>& packed)
{
    if(this->current != &node)
    {
        FinishFile();
        this->current = &node;
        this->blocks.emplace(this->store, NType::PLAIN_FILE, 1);
    }
    const bool isHole = std::ranges::all_of(data, [](quint8 value)
                                            {
                                                return value == 0;
                                            });
    if(isHole)
    {
        this->blocks->Add({});
        return;
    }
    const size_t blockSize = GetBlockSize(node.item->size);
    std::vector<quint8> block(data.begin(), data.end());
    block.resize(blockSize);
    this->blocks->Add(this->store.WriteData(block, packed, GetMethod(data.size(), blockSize)));
}

void NZfsBuilder::FinishFile()
{
    if(this->current == nullptr)
    {
        return;
    }
    const NZfsObject::NResult result = this->blocks->Finish();
    this->contents[this->current->index] = { result.pointers.front(), result.used, result.blockCount, static_cast<quint32>(GetBlockSize(this->current->item->size)), result.levels };
    this->blocks.reset();
    this->current = nullptr;
}

void NZfsBuilder::WriteFolders()
{
    constexpr unsigned KIND_SHIFT = 60;
    constexpr quint64 KIND_FOLDER = 4;
    constexpr quint64 KIND_FILE = 8;
    constexpr quint64 KIND_LINK = 10;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->IsDirectory())
        {
            continue;
        }
        NZfsTable names;
        for(const NPackNode* child : node->children)
        {
            const quint64 kind = child->IsDirectory() ? KIND_FOLDER : child->item->IsLink() ? KIND_LINK
                                                                                            : KIND_FILE;
            names.Add(NUnixNode::GetName(*child), GetNumber(*child) | (kind << KIND_SHIFT));
        }
        const NZfsTable::NResult table = names.Finish();
        NZfsObject object(this->store, NType::FILE_NAMES, 1);
        for(const std::vector<quint8>& block : table.blocks)
        {
            object.AddBlock(block);
        }
        const NZfsObject::NResult result = object.Finish();
        this->contents[node->index] = { result.pointers.front(), result.used, result.blockCount, static_cast<quint32>(table.blockSize), result.levels };
    }
}

NZfsTable NZfsBuilder::MakeKinds()
{
    constexpr unsigned ORDER_SHIFT = 16;
    constexpr unsigned SIZE_SHIFT = 24;
    NZfsTable table;
    for(size_t number = 0; number < KINDS.size(); number++)
    {
        const NKind& kind = KINDS[number];
        table.Add(QByteArray(kind.name.data(), kind.name.size()), number | (quint64{ kind.order } << ORDER_SHIFT) | (quint64{ kind.size } << SIZE_SHIFT));
    }
    return table;
}

NZfsTable NZfsBuilder::MakeLayouts()
{
    std::vector<quint16> link(FILE_LAYOUT.begin(), FILE_LAYOUT.end());
    link.push_back(TARGET);
    constexpr std::array<quint16, 1> TARGET_ONLY{ TARGET };
    NZfsTable table;
    table.AddNumbers(QByteArray::number(FILE_LAYOUT_NUMBER), FILE_LAYOUT);
    table.AddNumbers(QByteArray::number(LINK_LAYOUT_NUMBER), link);
    table.AddNumbers(QByteArray::number(TARGET_LAYOUT_NUMBER), TARGET_ONLY);
    return table;
}

// hasTarget: the target of a link comes behind the others
QByteArray NZfsBuilder::MakeAttributes(const NPackNode& node, bool hasTarget) const
{
    // Who may do what. This says the same as the mode.
    constexpr quint16 OWNER = 0x1000;
    constexpr quint16 OWNER_GROUP = 0x2040;
    constexpr quint16 EVERYONE = 0x4000;
    constexpr quint32 OWNER_RIGHTS = 0x1E0198;
    constexpr quint32 OTHER_RIGHTS = 0x120088;
    constexpr quint32 READ = 0x1;
    constexpr quint32 WRITE = 0x6;
    constexpr quint32 EXECUTE = 0x20;
    constexpr quint64 RULES_COUNT = 3;
    constexpr quint64 IS_SIMPLE = 0x40800000004; // the mode says everything
    constexpr quint64 IS_FOLDER = 0x40;
    constexpr quint64 CAN_ALL_EXECUTE = 0x100;
    constexpr quint32 EXECUTE_BITS = 0111;
    constexpr unsigned CLASS_BITS = 3;
    const quint32 mode = NUnixNode::GetMode(node);
    NByteBuilder rules;
    const auto addRule = [&rules, mode](quint16 who, quint32 rights, unsigned shift)
    {
        const quint32 bits = mode >> shift;
        rules.AddLe(quint16{ 0 }); // allow
        rules.AddLe(who);
        rules.AddLe(rights | ((bits & 4) != 0 ? READ : 0) | ((bits & 2) != 0 ? WRITE : 0) | ((bits & 1) != 0 ? EXECUTE : 0));
    };
    addRule(OWNER, OWNER_RIGHTS, 2 * CLASS_BITS);
    addRule(OWNER_GROUP, OTHER_RIGHTS, CLASS_BITS);
    addRule(EVERYONE, OTHER_RIGHTS, 0);

    const QByteArray target = GetTarget(node);
    const qsizetype rulesSize = static_cast<qsizetype>(rules.GetBytes().size());
    const quint64 time = static_cast<quint64>(NUnixNode::GetTime(node));
    const quint64 flags = IS_SIMPLE | (node.IsDirectory() ? IS_FOLDER : 0) | ((mode & EXECUTE_BITS) == EXECUTE_BITS ? CAN_ALL_EXECUTE : 0);
    NByteBuilder out;
    out.AddBytes(hasTarget ? MakeAttributeHeader(LINK_LAYOUT_NUMBER, { rulesSize, target.size() }) : MakeAttributeHeader(FILE_LAYOUT_NUMBER, { rulesSize }));
    out.AddLe(quint64{ mode });
    out.AddLe(node.IsDirectory() ? node.children.size() + 2 : NUnixNode::GetDataSize(node));
    out.AddLe(NZfsStore::TRANSACTION);
    out.AddLe(quint64{ 0 }); // user
    out.AddLe(quint64{ 0 }); // group
    out.AddLe(GetNumber(node.parent ? *node.parent : node));
    out.AddLe(flags);
    for(int field = 0; field < 4; field++) // read, written, changed, made
    {
        out.AddLe(time);
        out.AddLe(quint64{ 0 });
    }
    out.AddLe(quint64{ NUnixNode::GetLinkCount(node) });
    out.AddLe(RULES_COUNT);
    out.AddBytes(rules.GetBytes());
    if(hasTarget)
    {
        out.AddBytes(target);
    }
    return QByteArray(out.GetBytes());
}

void NZfsBuilder::AddNode(const NPackNode& node)
{
    const NContent& content = this->contents[node.index];
    NZfsObject::NHead head{ node.IsDirectory() ? NType::FILE_NAMES : NType::PLAIN_FILE, content.blockSize, NType::ATTRIBUTES, MakeAttributes(node, false), true };
    NZfsObject::NResult result{ { content.pointer }, content.levels, content.blockCount, content.used };
    const QByteArray target = GetTarget(node);
    if(!target.isEmpty())
    {
        head.bonus = MakeAttributes(node, true);
        if(head.bonus.size() > static_cast<qsizetype>(NZfsObject::MAX_BONUS))
        {
            // A long target has a block of its own.
            const QByteArray more = MakeAttributeHeader(TARGET_LAYOUT_NUMBER, { target.size() }) + target;
            std::vector<quint8> block(more.begin(), more.end());
            block.resize(AlignUp(block.size(), UNIT));
            if(block.size() > BLOCK_SIZE)
            {
                ThrowUnsupported(node.item->path);
            }
            const quint64 usedBefore = this->store.GetSums().used;
            head.bonus = MakeAttributes(node, false);
            head.more = this->store.Write(block, { NType::ATTRIBUTES });
            result.used += this->store.GetSums().used - usedBefore;
        }
    }
    AddObject(head, result);
}

void NZfsBuilder::AddObject(const NZfsObject::NHead& head, const NZfsObject::NResult& result)
{
    const std::vector<quint8> bytes = NZfsObject::Describe(head, result);
    this->objectBlock.insert(this->objectBlock.end(), bytes.begin(), bytes.end());
    this->blockObjects++;
    this->objectCount++;
    if(head.isCounted)
    {
        this->userSpace += result.used + NZfsObject::SIZE;
    }
    if(this->objectBlock.size() == OBJECTS_BLOCK)
    {
        this->objects->AddBlock(std::exchange(this->objectBlock, {}), std::exchange(this->blockObjects, 0));
    }
}

void NZfsBuilder::AddTable(NType type, NZfsTable table)
{
    const NZfsTable::NResult content = table.Finish();
    const NZfsObject::NHead head{ type, content.blockSize };
    NZfsObject object(this->store, type, NZfsObject::GetMaxPointers(head));
    for(const std::vector<quint8>& block : content.blocks)
    {
        object.AddBlock(block);
    }
    AddObject(head, object.Finish());
}

NZfsBuilder::NPointer NZfsBuilder::WriteObjects()
{
    constexpr int OBJECT_LEVELS = 6; // enough for all numbers that can ever be
    constexpr quint64 VERSION = 5;
    constexpr quint64 FILES_KIND = 2;
    constexpr quint64 HAS_USED_SPACE = 1;
    constexpr size_t KIND_PLACE = 704;
    constexpr size_t TABLES_PLACE = 1024;
    this->objects.emplace(this->store, NType::OBJECTS, 1);
    this->objectBlock.assign(NZfsObject::SIZE, 0); // number 0 is never used

    NZfsTable master;
    master.Add("VERSION", VERSION);
    master.Add("ROOT", ROOT);
    master.Add("DELETE_QUEUE", DELETED);
    master.Add("SA_ATTRS", ATTRIBUTES);
    master.Add("casesensitivity", 0);
    master.Add("normalization", 0);
    master.Add("utf8only", 0);
    AddTable(NType::MASTER, master);
    NZfsTable attributes;
    attributes.Add("REGISTRY", ATTRIBUTE_KINDS);
    attributes.Add("LAYOUTS", ATTRIBUTE_LAYOUTS);
    AddTable(NType::ATTRIBUTE_MASTER, attributes);
    AddTable(NType::DELETED, {});
    AddTable(NType::ATTRIBUTE_KINDS, MakeKinds());
    AddTable(NType::ATTRIBUTE_LAYOUTS, MakeLayouts());
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        AddNode(*node);
    }
    if(!this->objectBlock.empty())
    {
        this->objectBlock.resize(OBJECTS_BLOCK);
        this->objects->AddBlock(this->objectBlock, this->blockObjects);
    }

    NByteBuilder set;
    set.AddBytes(NZfsObject::Describe({ NType::OBJECTS, OBJECTS_BLOCK }, this->objects->Finish(OBJECT_LEVELS)));
    set.Pad(KIND_PLACE);
    set.AddLe(FILES_KIND);
    set.AddLe(HAS_USED_SPACE);
    set.Pad(TABLES_PLACE);
    for(int owner = 0; owner < 2; owner++) // the user and the group
    {
        NZfsTable space;
        space.Add("0", this->userSpace);
        const NZfsTable::NResult content = space.Finish();
        const NZfsObject::NHead head{ NType::USED_SPACE, content.blockSize };
        NZfsObject object(this->store, NType::USED_SPACE, NZfsObject::GetMaxPointers(head));
        object.AddBlock(content.blocks.front());
        set.AddBytes(NZfsObject::Describe(head, object.Finish()));
    }
    set.Pad(NZfsStore::SECTOR_SIZE);
    const NPointer pointer = this->store.Write(set.GetBytes(), { NType::OBJECT_SET, 0, this->objectCount });
    return pointer;
}

}
