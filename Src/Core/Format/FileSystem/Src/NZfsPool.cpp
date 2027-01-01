#include "NZfsPool.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockUnpacker.h"
#include "NByteParser.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 LABEL_SIZE = 256ULL * 1024;
constexpr quint64 DATA_START = 4ULL * 1024 * 1024; // addresses count from here
constexpr quint64 SECTOR = 512;
constexpr quint64 OBJECT_SIZE = 512;
constexpr quint64 MAX_BLOCK = 32ULL * 1024 * 1024;
constexpr int COPY_COUNT = 3;
constexpr qsizetype COPY_SIZE = 16;
constexpr int CACHE_SIZE = 64 * 1024 * 1024;

constexpr quint64 SMALL_TABLE = (1ULL << 63) + 3;
constexpr quint64 TABLE_HEADER = (1ULL << 63) + 1;
constexpr quint64 TABLE_LEAF = 1ULL << 63;

[[nodiscard]] quint64 Read64(const QByteArray& data, qsizetype position)
{
    return qFromLittleEndian<quint64>(data.constData() + position);
}

// What the properties of a block pointer say
struct NProps
{
    explicit NProps(const QByteArray& pointer)
        : value(Read64(pointer, 48))
    {
    }

    [[nodiscard]] quint64 Get(unsigned start, unsigned count) const
    {
        return (this->value >> start) & ((1ULL << count) - 1);
    }
    [[nodiscard]] bool IsInside() const // the data is in the pointer
    {
        return Get(39, 1) != 0;
    }

    quint64 value;
};

[[nodiscard]] bool IsChecksumRight(const QByteArray& data, const QByteArray& pointer)
{
    constexpr quint64 FLETCHER_4 = 7;
    constexpr quint64 DEFAULT = 1;
    constexpr quint64 SHA_256 = 8;
    constexpr qsizetype CHECKSUM_PLACE = 96;
    const NProps props(pointer);
    const quint64 kind = props.Get(40, 8);
    const bool isEncrypted = props.Get(61, 1) != 0;
    const QByteArray expected = pointer.sliced(CHECKSUM_PLACE);
    if(isEncrypted || IS_FUZZING)
    {
        return true;
    }
    if(kind == FLETCHER_4 || kind == DEFAULT)
    {
        const std::array<quint64, 4> sums = NZfsPool::GetFletcher4({ reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) });
        std::array<quint64, 4> stored{};
        qFromLittleEndian<quint64>(expected.constData(), stored.size(), stored.data());
        return sums == stored;
    }
    if(kind == SHA_256)
    {
        QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        for(qsizetype word = 0; word < hash.size(); word += sizeof(quint64))
        {
            std::reverse(hash.begin() + word, hash.begin() + word + static_cast<qsizetype>(sizeof(quint64)));
        }
        return hash == expected;
    }
    return true;
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data, qsizetype start, qsizetype size)
{
    return { reinterpret_cast<const quint8*>(data.constData()) + start, static_cast<size_t>(size) };
}

[[nodiscard]] QByteArray UnpackBlock(const QByteArray& packed, quint64 method, quint64 size)
{
    constexpr quint64 STORED = 2;
    constexpr quint64 LZJB = 3;
    constexpr quint64 EMPTY = 4;
    constexpr quint64 FIRST_ZLIB = 5;
    constexpr quint64 LAST_ZLIB = 13;
    constexpr quint64 ZERO_RUNS = 14;
    constexpr quint64 LZ4 = 15;
    constexpr quint64 ZSTD = 16;
    constexpr qsizetype SIZE_FIELD = 4;
    constexpr qsizetype ZSTD_HEADER = 8;
    NBlockMethod kind = NBlockMethod::STORED;
    qsizetype start = 0;
    qsizetype packedSize = packed.size();
    if(method == STORED)
    {
        return packed.left(static_cast<qsizetype>(size));
    }
    if(method == EMPTY)
    {
        return QByteArray(static_cast<qsizetype>(size), '\0');
    }
    if(method == LZJB)
    {
        kind = NBlockMethod::LZJB;
    }
    else if(method >= FIRST_ZLIB && method <= LAST_ZLIB)
    {
        kind = NBlockMethod::ZLIB;
    }
    else if(method == ZERO_RUNS)
    {
        kind = NBlockMethod::ZERO_RUNS;
    }
    else if(method == LZ4 || method == ZSTD)
    {
        kind = method == LZ4 ? NBlockMethod::LZ4 : NBlockMethod::ZSTD_BARE;
        start = method == LZ4 ? SIZE_FIELD : ZSTD_HEADER;
        if(packed.size() < start)
        {
            ThrowDamaged();
        }
        packedSize = qFromBigEndian<quint32>(packed.constData());
        if(packedSize > packed.size() - start)
        {
            ThrowDamaged();
        }
    }
    else
    {
        ThrowUnsupported(QStringLiteral("ZFS compression %1").arg(method));
    }
    const std::vector<quint8> data = NBlockUnpacker::UnpackAll(kind, ToSpan(packed, start, packedSize), static_cast<size_t>(size));
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

// The list of properties in the label
class NPairList final
{
public:
    explicit NPairList(const QByteArray& data)
        : parser(data)
    {
    }

    // Finds the number and the kind of the disk.
    void ReadDisk(quint64& number, QByteArray& kind)
    {
        constexpr quint64 ENCODING_SIZE = 4;
        this->parser.Skip(ENCODING_SIZE);
        ReadList(0, false, number, kind);
    }

private:
    void ReadList(int depth, bool isDisk, quint64& number, QByteArray& kind)
    {
        constexpr int MAX_DEPTH = 8;
        constexpr quint32 NUMBER = 8;
        constexpr quint32 TEXT = 9;
        constexpr quint32 LIST = 19;
        constexpr quint64 ALIGNMENT = 4;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        this->parser.Skip(2 * sizeof(quint32)); // version and flags
        while(true)
        {
            const quint64 start = this->parser.GetPos();
            const quint32 size = this->parser.ReadBe32();
            this->parser.Skip(sizeof(quint32));
            if(size == 0)
            {
                break;
            }
            const quint32 nameSize = this->parser.ReadBe32();
            const QByteArray name = this->parser.ReadBytes(nameSize);
            this->parser.Skip((ALIGNMENT - nameSize % ALIGNMENT) % ALIGNMENT);
            const quint32 type = this->parser.ReadBe32();
            this->parser.Skip(sizeof(quint32)); // how many
            if(type == LIST && name == "vdev_tree")
            {
                ReadList(depth + 1, true, number, kind);
            }
            else if(isDisk && type == NUMBER && name == "id")
            {
                number = this->parser.ReadBe64();
            }
            else if(isDisk && type == TEXT && name == "type")
            {
                kind = this->parser.ReadBytes(this->parser.ReadBe32());
            }
            this->parser.Seek(start + size);
        }
    }

    NByteParser parser;
};

}

quint64 NZfsPool::NValue::GetNumber() const
{
    if(this->itemSize != sizeof(quint64) || this->data.size() < static_cast<qsizetype>(sizeof(quint64)))
    {
        ThrowDamaged();
    }
    return qFromBigEndian<quint64>(this->data.constData());
}

std::array<quint64, 4> NZfsPool::GetFletcher4(std::span<const quint8> data)
{
    constexpr size_t WORD = sizeof(quint32);
    std::array<quint64, 4> sums{};
    for(size_t position = 0; position + WORD <= data.size(); position += WORD)
    {
        sums[0] += qFromLittleEndian<quint32>(data.data() + position);
        sums[1] += sums[0];
        sums[2] += sums[1];
        sums[3] += sums[2];
    }
    return sums;
}

NZfsPool::NZfsPool(NFileReaderPtr newFile)
    : file(std::move(newFile))
    , cache(CACHE_SIZE)
{
    ReadLabel();

    // Each change of the pool writes the next root into a ring. The newest good one counts.
    constexpr quint64 RING_START = 128ULL * 1024;
    constexpr quint64 STEP = 1024;
    constexpr quint64 MAGIC = 0x00BAB10C;
    constexpr qsizetype POINTER_PLACE = 40;
    constexpr int TRANSACTION_PLACE = 16;
    std::vector<std::pair<quint64, QByteArray>> roots;
    for(const quint64 label : { quint64{ 0 }, LABEL_SIZE })
    {
        const QByteArray ring = this->file->ReadBlock(label + RING_START, LABEL_SIZE - RING_START);
        for(quint64 position = 0; position < LABEL_SIZE - RING_START; position += STEP)
        {
            const qsizetype place = static_cast<qsizetype>(position);
            if(Read64(ring, place) == MAGIC)
            {
                roots.emplace_back(Read64(ring, place + TRANSACTION_PLACE), ring.sliced(place + POINTER_PLACE, POINTER_SIZE));
            }
        }
    }
    std::ranges::stable_sort(roots, std::ranges::greater(), &std::pair<quint64, QByteArray>::first);
    std::optional<NArchiveError> error;
    bool isOpen = false;
    for(const auto& [transaction, pointer] : roots)
    {
        try
        {
            this->mainSet = ReadSet(pointer);
            isOpen = true;
            break;
        }
        catch(const NArchiveError& newError)
        {
            error = error ? error : newError;
        }
    }
    if(!isOpen)
    {
        throw error.value_or(NArchiveError(NArchiveErrorKind::DAMAGED));
    }
}

void NZfsPool::ReadLabel()
{
    constexpr quint64 LIST_START = 16ULL * 1024;
    constexpr quint64 LIST_SIZE = 112ULL * 1024 - 40;
    QByteArray kind;
    NPairList(this->file->ReadBlock(LIST_START, LIST_SIZE)).ReadDisk(this->diskNumber, kind);
    if(kind == "raidz" || kind == "draid")
    {
        ThrowUnsupported(QStringLiteral("RAID-Z"));
    }
}

const NZfsPool::NObjectSet& NZfsPool::GetMainSet() const
{
    return this->mainSet;
}

NZfsPool::NObjectSet NZfsPool::ReadSet(const QByteArray& pointer) const
{
    constexpr qsizetype TYPE_PLACE = 704;
    const NBlock block = ReadPointer(pointer);
    if(block.size() < TYPE_PLACE + static_cast<qsizetype>(sizeof(quint64)))
    {
        ThrowDamaged();
    }
    NObjectSet set;
    set.table = ParseObject(block.left(static_cast<qsizetype>(OBJECT_SIZE)));
    set.type = Read64(block, TYPE_PLACE);
    return set;
}

NZfsPool::NObject NZfsPool::ParseObject(const QByteArray& data) const
{
    constexpr quint64 HEADER_SIZE = 64;
    constexpr quint8 HAS_SPILL = 4;
    constexpr quint8 MAX_POINTERS = 3;
    constexpr unsigned MIN_SHIFT = 10;
    constexpr unsigned MAX_SHIFT = 17;
    constexpr int MAX_LEVELS = 15;
    NObject object;
    NByteParser parser(data);
    object.type = parser.ReadU8();
    object.branchShift = parser.ReadU8();
    object.levels = parser.ReadU8();
    const quint8 pointerCount = parser.ReadU8();
    object.bonusType = parser.ReadU8();
    parser.Skip(2);
    const quint8 flags = parser.ReadU8();
    object.blockSize = parser.ReadLe16() * SECTOR;
    const quint16 bonusSize = parser.ReadLe16();
    parser.Seek(16);
    object.blockCount = parser.ReadLe64() + 1;
    if(object.type == 0)
    {
        return object;
    }
    if(pointerCount == 0 || pointerCount > MAX_POINTERS || object.levels == 0 || object.levels > MAX_LEVELS || object.branchShift < MIN_SHIFT || object.branchShift > MAX_SHIFT || object.blockSize == 0)
    {
        ThrowDamaged();
    }
    parser.Seek(HEADER_SIZE);
    object.pointers = parser.ReadBytes(quint64{ pointerCount } * POINTER_SIZE);
    object.bonus = parser.ReadBytes(std::min<quint64>(bonusSize, parser.GetLeft()));
    if((flags & HAS_SPILL) != 0)
    {
        object.spill = data.right(POINTER_SIZE);
    }
    return object;
}

NZfsPool::NObject NZfsPool::ReadObject(const NObjectSet& set, quint64 number) const
{
    constexpr qsizetype EXTRA_PLACE = 12;
    const quint64 perBlock = set.table.blockSize / OBJECT_SIZE;
    if(perBlock == 0)
    {
        ThrowDamaged();
    }
    const NBlock block = ReadBlock(set.table, number / perBlock);
    const qsizetype place = static_cast<qsizetype>(number % perBlock * OBJECT_SIZE);
    if(place + static_cast<qsizetype>(OBJECT_SIZE) > block.size())
    {
        ThrowDamaged();
    }
    const qsizetype size = (static_cast<quint8>(block.at(place + EXTRA_PLACE)) + 1) * static_cast<qsizetype>(OBJECT_SIZE);
    NObject object = ParseObject(block.mid(place, size));
    if(object.type == 0)
    {
        ThrowDamaged();
    }
    return object;
}

NZfsPool::NBlock NZfsPool::ReadBlock(const NObject& object, quint64 number) const
{
    constexpr unsigned POINTER_SHIFT = 7;
    const unsigned shift = object.branchShift - POINTER_SHIFT;
    if(number >= object.blockCount)
    {
        return {};
    }
    const unsigned topShift = shift * static_cast<unsigned>(object.levels - 1);
    const quint64 top = topShift < 64 ? number >> topShift : 0;
    if(top >= static_cast<quint64>(object.pointers.size() / POINTER_SIZE))
    {
        ThrowDamaged();
    }
    QByteArray pointer = object.pointers.sliced(static_cast<qsizetype>(top) * POINTER_SIZE, POINTER_SIZE);
    for(int level = object.levels - 2; level >= 0; level--)
    {
        const NBlock branch = ReadPointer(pointer);
        if(branch.isEmpty())
        {
            return {};
        }
        const unsigned levelShift = shift * static_cast<unsigned>(level);
        const quint64 index = (levelShift < 64 ? number >> levelShift : 0) & ((1ULL << shift) - 1);
        const qsizetype place = static_cast<qsizetype>(index) * POINTER_SIZE;
        if(place + POINTER_SIZE > branch.size())
        {
            ThrowDamaged();
        }
        pointer = branch.sliced(place, POINTER_SIZE);
    }
    NBlock block = ReadPointer(pointer);
    return block;
}

NZfsPool::NBlock NZfsPool::ReadPointer(const QByteArray& pointer) const
{
    constexpr qsizetype PROPS_PLACE = 48;
    constexpr qsizetype BIRTH_PLACE = 80;
    constexpr quint64 SET_TYPE = 11;
    const NProps props(pointer);
    const quint64 method = props.Get(32, 7);
    if(props.IsInside())
    {
        // The data is in all fields except for the properties and the time of birth.
        QByteArray packed = pointer.left(PROPS_PLACE) + pointer.sliced(PROPS_PLACE + 8, BIRTH_PLACE - PROPS_PLACE - 8) + pointer.sliced(BIRTH_PLACE + 8);
        packed.truncate(static_cast<qsizetype>(props.Get(25, 7) + 1));
        NBlock block = UnpackBlock(packed, method, props.Get(0, 25) + 1);
        return block;
    }
    if(Read64(pointer, 0) == 0 && Read64(pointer, 8) == 0)
    {
        return {}; // a hole
    }
    const quint64 size = (props.Get(0, 16) + 1) * SECTOR;
    const quint64 packedSize = (props.Get(16, 16) + 1) * SECTOR;
    const quint64 type = props.Get(48, 8);
    const quint64 level = props.Get(56, 5);
    const bool isEncrypted = props.Get(61, 1) != 0;
    if(props.Get(63, 1) == 0)
    {
        ThrowUnsupported(QStringLiteral("ZFS (big-endian)"));
    }
    if(isEncrypted && level == 0 && type != SET_TYPE)
    {
        ThrowUnsupported(QStringLiteral("ZFS encryption"));
    }
    if(size > MAX_BLOCK || packedSize > size)
    {
        ThrowDamaged();
    }
    const QByteArray key = pointer.left(COPY_SIZE);
    {
        const std::scoped_lock lock(this->cacheMutex);
        const NBlock* const kept = this->cache.object(key);
        if(kept != nullptr)
        {
            return *kept;
        }
    }
    for(int copy = 0; copy < COPY_COUNT; copy++)
    {
        const QByteArray packed = ReadCopy(pointer, copy, packedSize);
        if(packed.isEmpty() || !IsChecksumRight(packed, pointer))
        {
            continue;
        }
        constexpr quint64 PLAIN_FILE = 19;
        NBlock block = UnpackBlock(packed, method, size);
        if(level > 0 || type != PLAIN_FILE)
        {
            const std::scoped_lock lock(this->cacheMutex);
            this->cache.insert(key, new NBlock(block), block.size()); // the cache takes it
        }
        return block;
    }
    throw NArchiveError(NArchiveErrorKind::CHECKSUM);
}

QByteArray NZfsPool::ReadCopy(const QByteArray& pointer, int copy, quint64 size) const
{
    constexpr quint64 IS_GANG = 1ULL << 63;
    constexpr quint64 DISK_MASK = 0xFFFFFF;
    const quint64 first = Read64(pointer, copy * COPY_SIZE);
    const quint64 second = Read64(pointer, copy * COPY_SIZE + 8);
    if(first == 0 && second == 0)
    {
        return {};
    }
    if(((first >> 32) & DISK_MASK) != this->diskNumber)
    {
        ThrowUnsupported(QStringLiteral("ZFS with several disks"));
    }
    const quint64 offset = (second & ~IS_GANG) * SECTOR + DATA_START;
    QByteArray data = (second & IS_GANG) != 0 ? ReadGang(offset, size, 0) : this->file->Peek(offset, static_cast<size_t>(size));
    return static_cast<quint64>(data.size()) == size ? data : QByteArray();
}

// A block that was split because there was no free place of its size
QByteArray NZfsPool::ReadGang(quint64 offset, quint64 size, int depth) const
{
    constexpr int MAX_DEPTH = 8;
    constexpr quint64 IS_GANG = 1ULL << 63;
    const QByteArray header = this->file->Peek(offset, SECTOR);
    if(depth > MAX_DEPTH || static_cast<quint64>(header.size()) != SECTOR)
    {
        return {};
    }
    QByteArray data;
    for(int index = 0; index < COPY_COUNT && static_cast<quint64>(data.size()) < size; index++)
    {
        const QByteArray pointer = header.sliced(index * POINTER_SIZE, POINTER_SIZE);
        const quint64 place = Read64(pointer, 8);
        if(Read64(pointer, 0) == 0 && place == 0)
        {
            continue;
        }
        const quint64 partSize = (NProps(pointer).Get(16, 16) + 1) * SECTOR;
        const quint64 partOffset = (place & ~IS_GANG) * SECTOR + DATA_START;
        data += (place & IS_GANG) != 0 ? ReadGang(partOffset, partSize, depth + 1) : this->file->Peek(partOffset, static_cast<size_t>(partSize));
    }
    return data;
}

std::vector<NZfsPool::NValue> NZfsPool::ReadTable(const NObject& object) const
{
    constexpr quint64 MAX_BLOCKS = 1'000'000;
    std::vector<NValue> values;
    const NBlock first = ReadBlock(object, 0);
    if(first.size() < static_cast<qsizetype>(sizeof(quint64)) || object.blockCount > MAX_BLOCKS)
    {
        ThrowDamaged();
    }
    const quint64 kind = Read64(first, 0);
    if(kind == SMALL_TABLE)
    {
        AddSmallTable(values, first);
    }
    else if(kind == TABLE_HEADER)
    {
        for(quint64 number = 1; number < object.blockCount; number++)
        {
            const NBlock block = ReadBlock(object, number);
            if(block.size() >= static_cast<qsizetype>(sizeof(quint64)) && Read64(block, 0) == TABLE_LEAF)
            {
                AddLeaf(values, block);
            }
        }
    }
    else
    {
        ThrowDamaged();
    }
    return values;
}

void NZfsPool::AddSmallTable(std::vector<NValue>& values, const NBlock& block)
{
    constexpr qsizetype ITEM_SIZE = 64;
    constexpr qsizetype NAME_PLACE = 14;
    for(qsizetype place = ITEM_SIZE; place + ITEM_SIZE <= block.size(); place += ITEM_SIZE)
    {
        QByteArray name = block.sliced(place + NAME_PLACE, ITEM_SIZE - NAME_PLACE);
        name.truncate(std::max<qsizetype>(name.indexOf('\0'), 0));
        if(!name.isEmpty())
        {
            NValue value;
            value.name = name;
            value.itemSize = sizeof(quint64);
            value.data.resize(sizeof(quint64));
            qToBigEndian(Read64(block, place), value.data.data());
            values.push_back(std::move(value));
        }
    }
}

// Names and values are chains of small pieces.
void NZfsPool::AddLeaf(std::vector<NValue>& values, const NBlock& block)
{
    constexpr quint32 LEAF_MAGIC = 0x2AB1EAF;
    constexpr qsizetype HEADER_SIZE = 48;
    constexpr qsizetype PIECE_SIZE = 24;
    constexpr qsizetype PIECE_DATA = 21;
    constexpr quint8 ITEM = 252;
    constexpr quint8 BYTES = 251;
    constexpr qsizetype BYTES_PER_HASH = 32;
    if(block.size() < HEADER_SIZE || qFromLittleEndian<quint32>(block.constData() + 24) != LEAF_MAGIC)
    {
        ThrowDamaged();
    }
    const qsizetype start = HEADER_SIZE + block.size() / BYTES_PER_HASH * static_cast<qsizetype>(sizeof(quint16));
    const qsizetype count = (block.size() - start) / PIECE_SIZE;
    const auto readChain = [&](qsizetype piece, qsizetype size)
    {
        QByteArray data;
        while(data.size() < size)
        {
            const qsizetype place = start + piece * PIECE_SIZE;
            if(piece >= count || static_cast<quint8>(block.at(place)) != BYTES)
            {
                ThrowDamaged();
            }
            data += block.sliced(place + 1, std::min(PIECE_DATA, size - data.size()));
            piece = qFromLittleEndian<quint16>(block.constData() + place + 1 + PIECE_DATA);
        }
        return data;
    };
    for(qsizetype piece = 0; piece < count; piece++)
    {
        const qsizetype place = start + piece * PIECE_SIZE;
        if(static_cast<quint8>(block.at(place)) != ITEM)
        {
            continue;
        }
        const char* const fields = block.constData() + place;
        NValue value;
        value.itemSize = static_cast<quint8>(fields[1]);
        const qsizetype nameSize = qFromLittleEndian<quint16>(fields + 6);
        const qsizetype valueSize = qFromLittleEndian<quint16>(fields + 10) * static_cast<qsizetype>(value.itemSize);
        value.name = readChain(qFromLittleEndian<quint16>(fields + 4), nameSize);
        value.name.truncate(value.name.endsWith('\0') ? value.name.size() - 1 : value.name.size());
        value.data = readChain(qFromLittleEndian<quint16>(fields + 8), valueSize);
        values.push_back(std::move(value));
    }
}

}
