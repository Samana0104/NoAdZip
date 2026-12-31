#include "NBlendFile.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NGamePack.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("BLENDER");
constexpr size_t OLD_POINTER_SIZE = 4;
constexpr size_t POINTER_SIZE = 8;

[[nodiscard]] size_t GetNumberSize(NBlendNumber number)
{
    size_t size = 0;
    switch(number)
    {
    case NBlendNumber::NONE:
        break;
    case NBlendNumber::INT8:
    case NBlendNumber::UINT8:
        size = sizeof(quint8);
        break;
    case NBlendNumber::INT16:
    case NBlendNumber::UINT16:
        size = sizeof(quint16);
        break;
    case NBlendNumber::INT32:
    case NBlendNumber::UINT32:
    case NBlendNumber::FLOAT:
        size = sizeof(quint32);
        break;
    case NBlendNumber::INT64:
    case NBlendNumber::UINT64:
    case NBlendNumber::DOUBLE:
        size = sizeof(quint64);
        break;
    }
    return size;
}

[[nodiscard]] NBlendNumber FindNumber(const QByteArray& type)
{
    static const QHash<QByteArray, NBlendNumber> NUMBERS{
        { "char", NBlendNumber::INT8 },
        { "int8_t", NBlendNumber::INT8 },
        { "uchar", NBlendNumber::UINT8 },
        { "uint8_t", NBlendNumber::UINT8 },
        { "bool", NBlendNumber::UINT8 },
        { "short", NBlendNumber::INT16 },
        { "int16_t", NBlendNumber::INT16 },
        { "ushort", NBlendNumber::UINT16 },
        { "uint16_t", NBlendNumber::UINT16 },
        { "int", NBlendNumber::INT32 },
        { "int32_t", NBlendNumber::INT32 },
        { "long", NBlendNumber::INT32 }, // the size that Blender gives it
        { "ulong", NBlendNumber::UINT32 },
        { "uint32_t", NBlendNumber::UINT32 },
        { "int64_t", NBlendNumber::INT64 },
        { "uint64_t", NBlendNumber::UINT64 },
        { "float", NBlendNumber::FLOAT },
        { "double", NBlendNumber::DOUBLE },
    };
    const NBlendNumber number = NUMBERS.value(type, NBlendNumber::NONE);
    return number;
}

template <typename T>
[[nodiscard]] T Load(const char* bytes, bool isBig)
{
    const T value = isBig ? qFromBigEndian<T>(bytes) : qFromLittleEndian<T>(bytes);
    return value;
}

// The bytes must be there.
[[nodiscard]] double LoadNumber(const char* bytes, NBlendNumber number, bool isBig)
{
    double value = 0;
    switch(number)
    {
    case NBlendNumber::NONE:
        break;
    case NBlendNumber::INT8:
        value = static_cast<qint8>(*bytes);
        break;
    case NBlendNumber::UINT8:
        value = static_cast<quint8>(*bytes);
        break;
    case NBlendNumber::INT16:
        value = Load<qint16>(bytes, isBig);
        break;
    case NBlendNumber::UINT16:
        value = Load<quint16>(bytes, isBig);
        break;
    case NBlendNumber::INT32:
        value = Load<qint32>(bytes, isBig);
        break;
    case NBlendNumber::UINT32:
        value = Load<quint32>(bytes, isBig);
        break;
    case NBlendNumber::INT64:
        value = static_cast<double>(Load<qint64>(bytes, isBig));
        break;
    case NBlendNumber::UINT64:
        value = static_cast<double>(Load<quint64>(bytes, isBig));
        break;
    case NBlendNumber::FLOAT:
        value = std::bit_cast<float>(Load<quint32>(bytes, isBig));
        break;
    case NBlendNumber::DOUBLE:
        value = std::bit_cast<double>(Load<quint64>(bytes, isBig));
        break;
    }
    return value;
}

[[nodiscard]] quint64 LoadPointer(const char* bytes, size_t size, bool isBig)
{
    const quint64 pointer = size == POINTER_SIZE ? Load<quint64>(bytes, isBig) : Load<quint32>(bytes, isBig);
    return pointer;
}

// "*name[4][2]" and "(*name)()" become "name".
[[nodiscard]] QByteArray ReadFieldName(const QByteArray& full, NBlendField& field)
{
    qsizetype start = 0;
    while(start < full.size() && (full[start] == '*' || full[start] == '('))
    {
        field.isPointer = true;
        start++;
    }
    qsizetype end = start;
    while(end < full.size() && full[end] != '[' && full[end] != ')')
    {
        end++;
    }
    for(qsizetype open = full.indexOf('[', end); open >= 0; open = full.indexOf('[', open + 1))
    {
        const qsizetype close = full.indexOf(']', open);
        constexpr size_t MAX_COUNT = 1'000'000; // no structure is that large
        field.count *= static_cast<size_t>(std::max(full.mid(open + 1, close - open - 1).toInt(), 0));
        if(field.count > MAX_COUNT)
        {
            ThrowDamaged();
        }
    }
    const QByteArray name = full.mid(start, end - start);
    return name;
}

}

NBlendItem::NBlendItem(QByteArray data, const NBlendStruct* type, size_t block, bool isBig)
    : data(std::move(data))
    , type(type)
    , block(block)
    , isBig(isBig)
{
}

bool NBlendItem::IsEmpty() const
{
    return this->type == nullptr;
}

QByteArray NBlendItem::GetType() const
{
    return this->type == nullptr ? QByteArray() : this->type->name;
}

size_t NBlendItem::GetBlock() const
{
    return this->block;
}

bool NBlendItem::Contains(const QByteArray& field) const
{
    const bool isKnown = this->type != nullptr && this->type->fields.contains(field);
    return isKnown;
}

double NBlendItem::GetNumber(const QByteArray& field, size_t index) const
{
    double value = 0;
    if(Contains(field))
    {
        const NBlendField& found = *this->type->fields.constFind(field);
        const size_t offset = found.offset + index * found.itemSize;
        if(!found.isPointer && index < found.count && offset + found.itemSize <= static_cast<size_t>(this->data.size()))
        {
            value = LoadNumber(this->data.constData() + offset, found.number, this->isBig);
        }
    }
    return value;
}

int NBlendItem::GetInteger(const QByteArray& field, size_t index) const
{
    const double value = GetNumber(field, index);
    const bool isInside = value >= std::numeric_limits<int>::min() && value <= std::numeric_limits<int>::max();
    return isInside ? static_cast<int>(value) : 0;
}

quint64 NBlendItem::GetPointer(const QByteArray& field, size_t index) const
{
    quint64 value = 0;
    if(Contains(field))
    {
        const NBlendField& found = *this->type->fields.constFind(field);
        const size_t offset = found.offset + index * found.itemSize;
        if(found.isPointer && index < found.count && offset + found.itemSize <= static_cast<size_t>(this->data.size()))
        {
            value = LoadPointer(this->data.constData() + offset, found.itemSize, this->isBig);
        }
    }
    return value;
}

QByteArray NBlendItem::GetText(const QByteArray& field) const
{
    QByteArray text;
    if(Contains(field))
    {
        const NBlendField& found = *this->type->fields.constFind(field);
        if(!found.isPointer && found.itemSize == 1)
        {
            text = this->data.mid(static_cast<qsizetype>(found.offset), static_cast<qsizetype>(found.count));
            const qsizetype end = text.indexOf('\0');
            text.truncate(end < 0 ? text.size() : end);
        }
    }
    return text;
}

NBlendColumn::NBlendColumn(QByteArray data, size_t stride, NBlendField field, bool isBig)
    : data(std::move(data))
    , stride(std::max<size_t>(stride, 1))
    , field(std::move(field))
    , isBig(isBig)
{
}

size_t NBlendColumn::GetCount() const
{
    return static_cast<size_t>(this->data.size()) / this->stride;
}

double NBlendColumn::Get(size_t row, size_t index) const
{
    const size_t offset = this->field.offset + index * this->field.itemSize;
    if(row >= GetCount() || offset + this->field.itemSize > this->stride)
    {
        ThrowDamaged();
    }
    const double value = LoadNumber(this->data.constData() + row * this->stride + offset, this->field.number, this->isBig);
    return value;
}

qint64 NBlendColumn::GetInteger(size_t row, size_t index) const
{
    constexpr double MAX_VALUE = 1e15;
    const double value = Get(row, index);
    return std::abs(value) <= MAX_VALUE ? static_cast<qint64>(value) : 0;
}

NBlendFile::NBlendFile(NFileReaderPtr file)
    : file(std::move(file))
{
    constexpr quint64 HEAD_SIZE = 12;     // BLENDER-v402
    constexpr quint64 NEW_HEAD_SIZE = 17; // BLENDER17-01v0502
    constexpr qsizetype NEW_ENDIAN_PLACE = 12;
    constexpr qsizetype NEW_VERSION_SIZE = 4;
    constexpr qsizetype VERSION_SIZE = 3;
    const QByteArray head = this->file->ReadBlock(0, HEAD_SIZE);
    const char size = head[MAGIC.size()];
    if(size == '-' || size == '_')
    {
        this->pointerSize = size == '-' ? POINTER_SIZE : OLD_POINTER_SIZE;
        this->isBig = head[MAGIC.size() + 1] == 'V';
        this->version = head.right(VERSION_SIZE).toInt();
        ReadBlocks(HEAD_SIZE, false);
    }
    else
    {
        const QByteArray full = this->file->ReadBlock(0, NEW_HEAD_SIZE);
        if(!full.mid(MAGIC.size()).startsWith("17-01v"))
        {
            ThrowUnsupported(QString::fromLatin1(full.mid(MAGIC.size(), NEW_ENDIAN_PLACE - MAGIC.size())));
        }
        this->pointerSize = POINTER_SIZE;
        this->version = full.right(NEW_VERSION_SIZE).toInt();
        ReadBlocks(NEW_HEAD_SIZE, true);
    }
}

bool NBlendFile::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith(MAGIC);
    return isMatch;
}

void NBlendFile::ReadBlocks(quint64 pos, bool isNew)
{
    constexpr size_t CODE_SIZE = 4;
    constexpr size_t NEW_HEAD_SIZE = 32;
    constexpr size_t PLAIN_SIZE = 16; // a block header without the pointer
    const size_t headSize = isNew ? NEW_HEAD_SIZE : PLAIN_SIZE + this->pointerSize;
    bool hasStructs = false;
    while(pos + headSize <= this->file->GetSize())
    {
        const QByteArray head = this->file->ReadBlock(pos, headSize);
        const char* place = head.constData() + CODE_SIZE;
        const auto takeNumber = [this, &place]
        {
            const quint32 value = Load<quint32>(place, this->isBig);
            place += sizeof(value);
            return value;
        };
        const auto takePointer = [this, &place]
        {
            const quint64 value = LoadPointer(place, this->pointerSize, this->isBig);
            place += this->pointerSize;
            return value;
        };
        NBlock block;
        const QByteArray code = head.left(CODE_SIZE);
        block.code = code.left(code.indexOf('\0') < 0 ? code.size() : code.indexOf('\0'));
        if(isNew)
        {
            block.type = takeNumber();
            block.pointer = takePointer();
            block.data.size = takePointer();
        }
        else
        {
            block.data.size = takeNumber();
            block.pointer = takePointer();
            block.type = takeNumber();
        }
        block.data.offset = pos + headSize;
        if(block.code == "ENDB")
        {
            break;
        }
        if(block.data.size > this->file->GetSize() - block.data.offset || this->blocks.size() >= NGamePack::MAX_FILES)
        {
            ThrowDamaged();
        }
        pos = block.data.offset + block.data.size;
        if(block.code == "DNA1")
        {
            constexpr quint64 MAX_SIZE = 64ULL * 1024 * 1024;
            if(block.data.size > MAX_SIZE)
            {
                ThrowDamaged();
            }
            ReadStructs(this->file->ReadBlock(block.data.offset, block.data.size));
            hasStructs = true;
        }
        const size_t number = this->blocks.size();
        const bool isData = block.code == "DATA";
        block.group = !isData || number == 0 ? number : this->blocks.back().group;
        if(isData)
        {
            this->pointers.emplace_back(block.pointer, number);
        }
        this->blocks.push_back(std::move(block));
    }
    if(!hasStructs)
    {
        ThrowDamaged();
    }
    std::ranges::sort(this->pointers);
    for(size_t number = 0; number < this->blocks.size(); number++)
    {
        const NBlock& block = this->blocks[number];
        const NBlendStruct* const type = block.type < this->structs.size() ? &this->structs[block.type] : nullptr;
        if(block.code != "DATA" && type != nullptr && type->fields.value("id").type == "ID")
        {
            this->named.insert(block.pointer, number);
        }
    }
}

void NBlendFile::ReadStructs(const QByteArray& data)
{
    constexpr qsizetype MARK_SIZE = 4;
    constexpr qsizetype ALIGNMENT = 4;
    qsizetype pos = MARK_SIZE; // "SDNA"
    const auto takeMark = [&data, &pos](QByteArrayView mark)
    {
        pos = (pos + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        if(QByteArrayView(data).sliced(std::min(pos, data.size())).first(std::min(mark.size(), std::max<qsizetype>(data.size() - pos, 0))) != mark)
        {
            ThrowDamaged();
        }
        pos += mark.size();
    };
    const auto takeShort = [this, &data, &pos]
    {
        if(pos + static_cast<qsizetype>(sizeof(quint16)) > data.size())
        {
            ThrowDamaged();
        }
        const quint16 value = Load<quint16>(data.constData() + pos, this->isBig);
        pos += sizeof(value);
        return static_cast<size_t>(value);
    };
    const auto takeCount = [this, &data, &pos]
    {
        if(pos + static_cast<qsizetype>(sizeof(quint32)) > data.size())
        {
            ThrowDamaged();
        }
        const quint32 value = Load<quint32>(data.constData() + pos, this->isBig);
        pos += sizeof(value);
        NGamePack::CheckCount(value, 1, static_cast<quint64>(data.size() - pos));
        return static_cast<size_t>(value);
    };
    const auto takeNames = [&data, &pos, &takeCount]
    {
        std::vector<QByteArray> names(takeCount());
        for(QByteArray& name : names)
        {
            const qsizetype end = data.indexOf('\0', pos);
            if(end < 0)
            {
                ThrowDamaged();
            }
            name = data.mid(pos, end - pos);
            pos = end + 1;
        }
        return names;
    };

    takeMark("NAME");
    const std::vector<QByteArray> names = takeNames();
    takeMark("TYPE");
    const std::vector<QByteArray> types = takeNames();
    takeMark("TLEN");
    std::vector<size_t> sizes(types.size());
    for(size_t& size : sizes)
    {
        size = takeShort();
    }
    takeMark("STRC");
    this->structs.assign(takeCount(), {});
    this->structNumbers.clear();
    for(NBlendStruct& item : this->structs)
    {
        const size_t type = takeShort();
        const size_t fieldCount = takeShort();
        if(type >= types.size())
        {
            ThrowDamaged();
        }
        item.name = types[type];
        item.size = sizes[type];
        size_t offset = 0;
        for(size_t number = 0; number < fieldCount; number++)
        {
            const size_t fieldType = takeShort();
            const size_t fieldName = takeShort();
            if(fieldType >= types.size() || fieldName >= names.size())
            {
                ThrowDamaged();
            }
            NBlendField field;
            const QByteArray name = ReadFieldName(names[fieldName], field);
            field.type = types[fieldType];
            field.itemSize = field.isPointer ? this->pointerSize : sizes[fieldType];
            field.offset = offset;
            const NBlendNumber kind = FindNumber(field.type);
            field.number = !field.isPointer && GetNumberSize(kind) == field.itemSize ? kind : NBlendNumber::NONE;
            offset += field.itemSize * field.count;
            item.fields.insert(name, std::move(field));
        }
        this->structNumbers.insert(item.name, static_cast<size_t>(&item - this->structs.data()));
    }
}

const NFileReaderPtr& NBlendFile::GetFile() const
{
    return this->file;
}

int NBlendFile::GetVersion() const
{
    return this->version;
}

std::optional<size_t> NBlendFile::FindBlock(quint64 pointer, size_t owner) const
{
    std::optional<size_t> found;
    if(pointer == 0)
    {
        return found;
    }
    // Memory is used again, so other blocks can have the same place.
    const auto next = std::ranges::lower_bound(this->pointers, std::pair(pointer, this->blocks[owner].group));
    if(next != this->pointers.end() && next->first == pointer && this->blocks[next->second].group == this->blocks[owner].group)
    {
        found = next->second;
    }
    else
    {
        found = FindNamed(pointer);
    }
    return found;
}

quint64 NBlendFile::GetPointer(const NBlendItem& item) const
{
    return item.IsEmpty() ? 0 : this->blocks[item.block].pointer;
}

std::optional<size_t> NBlendFile::FindNamed(quint64 pointer) const
{
    const auto found = this->named.constFind(pointer);
    return pointer == 0 || found == this->named.cend() ? std::nullopt : std::optional<size_t>(*found);
}

NBlendItem NBlendFile::ReadBlock(size_t block, size_t index) const
{
    const NBlock& found = this->blocks[block];
    NBlendItem item;
    if(found.type < this->structs.size())
    {
        const NBlendStruct& type = this->structs[found.type];
        const quint64 offset = index * type.size;
        if(offset < found.data.size)
        {
            const quint64 size = std::min<quint64>(type.size, found.data.size - offset);
            item = NBlendItem(this->file->ReadBlock(found.data.offset + offset, size), &type, block, this->isBig);
        }
    }
    return item;
}

std::vector<NBlendItem> NBlendFile::ReadNamed() const
{
    std::vector<size_t> numbers(this->named.cbegin(), this->named.cend());
    std::ranges::sort(numbers);
    std::vector<NBlendItem> items;
    items.reserve(numbers.size());
    for(const size_t number : numbers)
    {
        items.push_back(ReadBlock(number, 0));
    }
    return items;
}

NBlendItem NBlendFile::Read(quint64 pointer, const NBlendItem& owner, size_t index) const
{
    const std::optional<size_t> block = FindBlock(pointer, owner.GetBlock());
    NBlendItem item;
    if(block.has_value())
    {
        item = ReadBlock(*block, index);
    }
    return item;
}

NBlendItem NBlendFile::ReadPart(const NBlendItem& owner, const QByteArray& field) const
{
    NBlendItem part;
    if(owner.Contains(field))
    {
        const NBlendField& found = *owner.type->fields.constFind(field);
        const auto number = this->structNumbers.constFind(found.type);
        if(!found.isPointer && number != this->structNumbers.cend())
        {
            const QByteArray data = owner.data.mid(static_cast<qsizetype>(found.offset), static_cast<qsizetype>(found.itemSize));
            part = NBlendItem(data, &this->structs[*number], owner.block, this->isBig);
        }
    }
    return part;
}

std::vector<NBlendItem> NBlendFile::ReadList(const NBlendItem& owner, const QByteArray& list) const
{
    std::vector<NBlendItem> items;
    QSet<quint64> seen;
    quint64 pointer = ReadPart(owner, list).GetPointer("first");
    while(pointer != 0 && !seen.contains(pointer))
    {
        seen.insert(pointer);
        NBlendItem item = Read(pointer, owner);
        pointer = item.GetPointer("next");
        if(!item.IsEmpty())
        {
            items.push_back(std::move(item));
        }
    }
    return items;
}

std::optional<NExtent> NBlendFile::FindData(quint64 pointer, const NBlendItem& owner) const
{
    const std::optional<size_t> block = FindBlock(pointer, owner.GetBlock());
    return block.has_value() ? std::optional<NExtent>(this->blocks[*block].data) : std::nullopt;
}

QByteArray NBlendFile::ReadAll(quint64 pointer, const NBlendItem& owner) const
{
    const std::optional<NExtent> data = FindData(pointer, owner);
    QByteArray bytes;
    if(data.has_value())
    {
        bytes = this->file->ReadBlock(data->offset, data->size);
    }
    return bytes;
}

NBlendColumn NBlendFile::ReadColumn(quint64 pointer, const NBlendItem& owner, const QByteArray& type, const QByteArray& field) const
{
    const auto number = this->structNumbers.constFind(type);
    NBlendColumn column;
    if(number != this->structNumbers.cend())
    {
        const NBlendStruct& found = this->structs[*number];
        if(found.fields.contains(field))
        {
            column = NBlendColumn(ReadAll(pointer, owner), found.size, found.fields.value(field), this->isBig);
        }
    }
    return column;
}

NBlendColumn NBlendFile::ReadColumn(quint64 pointer, const NBlendItem& owner, NBlendNumber number, size_t groupSize) const
{
    NBlendField field;
    field.number = number;
    field.itemSize = GetNumberSize(number);
    field.count = groupSize;
    const size_t stride = field.itemSize * groupSize;
    NBlendColumn column(ReadAll(pointer, owner), stride, std::move(field), this->isBig);
    return column;
}

std::vector<quint64> NBlendFile::ReadPointers(quint64 pointer, const NBlendItem& owner) const
{
    const QByteArray data = ReadAll(pointer, owner);
    std::vector<quint64> targets(static_cast<size_t>(data.size()) / this->pointerSize);
    for(size_t index = 0; index < targets.size(); index++)
    {
        targets[index] = LoadPointer(data.constData() + index * this->pointerSize, this->pointerSize, this->isBig);
    }
    return targets;
}

QByteArray NBlendFile::ReadPreview() const
{
    constexpr quint64 HEAD_SIZE = 8;
    constexpr quint32 MAX_SIDE = 4096;
    const auto block = std::ranges::find(this->blocks, QByteArray("TEST"), &NBlock::code);
    QByteArray picture;
    if(block == this->blocks.end() || block->data.size < HEAD_SIZE)
    {
        return picture;
    }
    const QByteArray data = this->file->ReadBlock(block->data.offset, std::min<quint64>(block->data.size, HEAD_SIZE + quint64{ MAX_SIDE } * MAX_SIDE * NPngImage::PIXEL_SIZE));
    const quint32 width = Load<quint32>(data.constData(), this->isBig);
    const quint32 height = Load<quint32>(data.constData() + HEAD_SIZE / 2, this->isBig);
    const quint64 rowSize = quint64{ width } * NPngImage::PIXEL_SIZE;
    if(width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE || HEAD_SIZE + rowSize * height > static_cast<quint64>(data.size()))
    {
        return picture;
    }
    std::vector<quint8> pixels(static_cast<size_t>(rowSize * height));
    for(quint32 row = 0; row < height; row++)
    {
        std::memcpy(pixels.data() + row * rowSize, data.constData() + HEAD_SIZE + (height - 1 - row) * rowSize, static_cast<size_t>(rowSize));
    }
    picture = NPngImage::Make(width, height, pixels);
    return picture;
}

}
