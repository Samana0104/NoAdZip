#include "NZfsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockSource.h"
#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned OBJECT_BITS = 48; // numbers have the index of the dataset above them
constexpr quint64 OBJECT_MASK = (1ULL << OBJECT_BITS) - 1;
constexpr quint8 ATTRIBUTES_TYPE = 44;
constexpr quint8 OLD_ATTRIBUTES_TYPE = 17;
constexpr quint64 FILES = 2; // the type of a file system
constexpr quint64 VIRTUAL_DISK = 3;
constexpr quint64 DISK_OBJECT = 1;

[[nodiscard]] std::optional<quint64> FindNumber(const std::vector<NZfsPool::NValue>& table, const QByteArray& name)
{
    const auto found = std::ranges::find(table, name, &NZfsPool::NValue::name);
    return found == table.end() ? std::nullopt : std::optional(found->GetNumber());
}

}

NZfsVolume::NZfsVolume(NFileReaderPtr file)
    : pool(std::move(file))
{
    constexpr quint64 DIRECTORY_OBJECT = 1;
    const NZfsPool::NObjectSet& set = this->pool.GetMainSet();
    const std::optional<quint64> top = FindNumber(this->pool.ReadTable(this->pool.ReadObject(set, DIRECTORY_OBJECT)), "root_dataset");
    const std::optional<quint64> found = top ? AddDataset(*top, 0) : std::nullopt;
    if(!found)
    {
        ThrowDamaged();
    }
    this->root = *found;
}

bool NZfsVolume::IsMatch(const NFileReader& file)
{
    constexpr quint64 RING_START = 128ULL * 1024;
    constexpr quint64 RING_SIZE = 128ULL * 1024;
    constexpr qsizetype STEP = 1024;
    const QByteArray magic = QByteArrayLiteral("\x0C\xB1\xBA\x00\x00\x00\x00\x00");
    const QByteArray ring = file.Peek(RING_START, RING_SIZE);
    for(qsizetype position = 0; position + STEP <= ring.size(); position += STEP)
    {
        if(ring.mid(position, magic.size()) == magic)
        {
            return true;
        }
    }
    return false;
}

std::optional<quint64> NZfsVolume::AddDataset(quint64 directory, int depth)
{
    constexpr int MAX_DEPTH = 50;
    constexpr size_t MAX_DATASETS = 0xFFFF;
    constexpr quint64 MASTER_OBJECT = 1;
    constexpr qsizetype POINTER_PLACE = 128;
    if(depth > MAX_DEPTH || this->datasets.size() >= MAX_DATASETS)
    {
        ThrowDamaged();
    }
    const NZfsPool::NObjectSet& main = this->pool.GetMainSet();
    NByteParser parser(this->pool.ReadObject(main, directory).bonus);
    parser.Skip(sizeof(quint64));
    const quint64 head = parser.ReadLe64();
    parser.Seek(32);
    const quint64 children = parser.ReadLe64();
    if(head == 0)
    {
        return std::nullopt;
    }
    const QByteArray description = this->pool.ReadObject(main, head).bonus;
    if(description.size() < POINTER_PLACE + NZfsPool::POINTER_SIZE)
    {
        ThrowDamaged();
    }
    NDataset dataset;
    dataset.set = this->pool.ReadSet(description.sliced(POINTER_PLACE, NZfsPool::POINTER_SIZE));
    const quint64 index = this->datasets.size();
    if(dataset.set.type == FILES)
    {
        const std::vector<NZfsPool::NValue> table = this->pool.ReadTable(this->pool.ReadObject(dataset.set, MASTER_OBJECT));
        dataset.root = FindNumber(table, "ROOT").value_or(0);
        if(dataset.root == 0 || dataset.root > OBJECT_MASK)
        {
            ThrowDamaged();
        }
        const std::optional<quint64> attributes = FindNumber(table, "SA_ATTRS");
        if(attributes)
        {
            ReadAttributeKinds(dataset, *attributes);
        }
    }
    else if(dataset.set.type != VIRTUAL_DISK)
    {
        return std::nullopt;
    }
    const quint64 first = (index << OBJECT_BITS) | (dataset.root != 0 ? dataset.root : DISK_OBJECT);
    this->datasets.push_back(std::move(dataset));

    if(children != 0)
    {
        std::vector<NName> names;
        for(const NZfsPool::NValue& child : this->pool.ReadTable(this->pool.ReadObject(main, children)))
        {
            if(child.name.startsWith('$'))
            {
                continue; // for the pool itself
            }
            try
            {
                const std::optional<quint64> id = AddDataset(child.GetNumber(), depth + 1);
                if(id)
                {
                    const bool isDisk = this->datasets.at(*id >> OBJECT_BITS).root == 0;
                    names.push_back({ *id, NNameDecoder::Decode(child.name) + (isDisk ? QStringLiteral(".raw") : QString()) });
                }
            }
            catch(const NArchiveError& error)
            {
                // The others can still be read, such as next to an encrypted one.
                if(error.GetKind() != NArchiveErrorKind::UNSUPPORTED)
                {
                    throw;
                }
            }
        }
        this->datasets.at(index).children = std::move(names);
    }
    return first;
}

void NZfsVolume::ReadAttributeKinds(NDataset& dataset, quint64 tableObject) const
{
    constexpr unsigned SIZE_SHIFT = 24;
    const std::map<QByteArray, NAttribute> KINDS{
        { "ZPL_MODE", NAttribute::MODE },
        { "ZPL_SIZE", NAttribute::SIZE },
        { "ZPL_MTIME", NAttribute::MODIFIED },
        { "ZPL_LINKS", NAttribute::LINKS },
        { "ZPL_SYMLINK", NAttribute::TARGET },
    };
    const std::vector<NZfsPool::NValue> table = this->pool.ReadTable(this->pool.ReadObject(dataset.set, tableObject));
    const std::optional<quint64> registry = FindNumber(table, "REGISTRY");
    const std::optional<quint64> layouts = FindNumber(table, "LAYOUTS");
    if(!registry || !layouts)
    {
        return; // no file yet
    }
    for(const NZfsPool::NValue& item : this->pool.ReadTable(this->pool.ReadObject(dataset.set, *registry)))
    {
        const quint64 value = item.GetNumber();
        const auto kind = KINDS.find(item.name);
        dataset.attributes[static_cast<quint16>(value)] = { kind == KINDS.end() ? NAttribute::OTHER : kind->second, static_cast<quint16>(value >> SIZE_SHIFT) };
    }
    for(const NZfsPool::NValue& item : this->pool.ReadTable(this->pool.ReadObject(dataset.set, *layouts)))
    {
        if(item.itemSize != sizeof(quint16))
        {
            ThrowDamaged();
        }
        std::vector<quint16>& order = dataset.layouts[item.name.toUShort()];
        for(qsizetype place = 0; place + 2 <= item.data.size(); place += 2)
        {
            order.push_back(qFromBigEndian<quint16>(item.data.constData() + place));
        }
    }
}

NZfsVolume::NStat NZfsVolume::ReadStat(const NDataset& dataset, const NZfsPool::NObject& object) const
{
    NStat stat;
    if(object.bonusType == OLD_ATTRIBUTES_TYPE)
    {
        constexpr quint64 HEADER_SIZE = 264;
        NByteParser parser(object.bonus);
        parser.Seek(16);
        stat.seconds = static_cast<qint64>(parser.ReadLe64());
        parser.Seek(72);
        stat.mode = static_cast<quint32>(parser.ReadLe64());
        stat.size = parser.ReadLe64();
        parser.Seek(96);
        stat.linkCount = parser.ReadLe64();
        parser.Seek(HEADER_SIZE);
        if(stat.size <= parser.GetLeft())
        {
            stat.target = parser.ReadBytes(stat.size);
        }
        return stat;
    }
    if(object.bonusType != ATTRIBUTES_TYPE)
    {
        ThrowDamaged();
    }
    AddAttributes(stat, dataset, object.bonus);
    if(!object.spill.isEmpty())
    {
        AddAttributes(stat, dataset, this->pool.ReadPointer(object.spill));
    }
    return stat;
}

void NZfsVolume::AddAttributes(NStat& stat, const NDataset& dataset, const QByteArray& data) const
{
    constexpr quint32 MAGIC = 0x2F505A;
    constexpr unsigned LAYOUT_BITS = 10;
    constexpr quint64 ALIGNMENT = 8;
    NByteParser sizes(data);
    if(sizes.ReadLe32() != MAGIC)
    {
        ThrowDamaged();
    }
    const quint16 info = sizes.ReadLe16();
    const auto layout = dataset.layouts.find(info & ((1U << LAYOUT_BITS) - 1));
    if(layout == dataset.layouts.end())
    {
        ThrowDamaged();
    }
    quint64 position = (info >> LAYOUT_BITS) * ALIGNMENT;
    NByteParser parser(data);
    for(const quint16 number : layout->second)
    {
        const auto kind = dataset.attributes.find(number);
        if(kind == dataset.attributes.end())
        {
            ThrowDamaged();
        }
        const quint16 size = kind->second.size != 0 ? kind->second.size : sizes.ReadLe16();
        parser.Seek(position);
        switch(kind->second.attribute)
        {
        case NAttribute::MODE:
            stat.mode = static_cast<quint32>(parser.ReadLe64());
            break;
        case NAttribute::SIZE:
            stat.size = parser.ReadLe64();
            break;
        case NAttribute::MODIFIED:
            stat.seconds = static_cast<qint64>(parser.ReadLe64());
            break;
        case NAttribute::LINKS:
            stat.linkCount = parser.ReadLe64();
            break;
        case NAttribute::TARGET:
            stat.target = parser.ReadBytes(size);
            break;
        case NAttribute::OTHER:
            break;
        }
        position += (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }
}

quint64 NZfsVolume::GetRoot() const
{
    return this->root;
}

std::optional<NVolume::NNode> NZfsVolume::ReadNode(quint64 id)
{
    const NDataset& dataset = this->datasets.at(id >> OBJECT_BITS);
    const NZfsPool::NObject object = this->pool.ReadObject(dataset.set, id & OBJECT_MASK);
    std::optional<NNode> node;
    if(dataset.root == 0)
    {
        constexpr quint64 PROPERTIES_OBJECT = 2;
        const quint64 size = FindNumber(this->pool.ReadTable(this->pool.ReadObject(dataset.set, PROPERTIES_OBJECT)), "size").value_or(0);
        constexpr quint32 NORMAL_FILE = 0100644;
        node = MakeNode(NORMAL_FILE, size, 0, 1);
        return node;
    }
    const NStat stat = ReadStat(dataset, object);
    node = MakeNode(stat.mode, stat.size, stat.seconds, stat.linkCount);
    if(node && node->entry.isLinkData && !stat.target.isEmpty())
    {
        node->entry.linkTarget = NNameDecoder::Decode(stat.target);
        node->entry.isLinkData = false;
        node->entry.size = 0;
        node->hasData = false;
    }
    return node;
}

std::vector<NVolume::NName> NZfsVolume::ReadNames(quint64 id)
{
    const quint64 index = id >> OBJECT_BITS;
    const NDataset& dataset = this->datasets.at(index);
    std::vector<NName> names;
    if((id & OBJECT_MASK) == dataset.root)
    {
        names = dataset.children;
    }
    const size_t childCount = names.size();
    for(const NZfsPool::NValue& item : this->pool.ReadTable(this->pool.ReadObject(dataset.set, id & OBJECT_MASK)))
    {
        const QString name = NNameDecoder::Decode(item.name);
        // The directory where another file system is mounted cannot be seen.
        const auto childrenEnd = names.begin() + static_cast<ptrdiff_t>(childCount);
        const bool isHidden = std::find_if(names.begin(), childrenEnd, [&name](const NName& child)
                                           {
                                               return child.name == name;
                                           }) != childrenEnd;
        if(!isHidden)
        {
            names.push_back({ (index << OBJECT_BITS) | (item.GetNumber() & OBJECT_MASK), name });
        }
    }
    return names;
}

NSourcePtr NZfsVolume::OpenData(quint64 id) const
{
    const NDataset& dataset = this->datasets.at(id >> OBJECT_BITS);
    const auto object = std::make_shared<const NZfsPool::NObject>(this->pool.ReadObject(dataset.set, id & OBJECT_MASK));
    quint64 blockCount = object->blockCount;
    if(dataset.root != 0)
    {
        const quint64 size = ReadStat(dataset, *object).size;
        blockCount = size / object->blockSize + (size % object->blockSize != 0 ? 1 : 0);
    }
    else
    {
        blockCount = std::numeric_limits<qint64>::max() / object->blockSize; // the reader knows the size
    }
    NSourcePtr source = std::make_unique<NBlockSource>(blockCount, object->blockSize, [this, object](quint64 index)
                                                       {
                                                           const QByteArray block = this->pool.ReadBlock(*object, index);
                                                           std::vector<quint8> data(block.begin(), block.end());
                                                           data.resize(static_cast<size_t>(object->blockSize)); // a hole is empty
                                                           return data;
                                                       });
    return source;
}

}
