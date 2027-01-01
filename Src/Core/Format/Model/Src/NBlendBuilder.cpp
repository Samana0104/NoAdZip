#include "NBlendBuilder.h"

namespace NoAdZip
{

namespace
{

struct NPlainType
{
    const char* name;
    NBlendNumber number;
    size_t size;
};

// Blender knows these by their positions in the list.
constexpr std::array PLAIN_TYPES{
    NPlainType{ "char", NBlendNumber::INT8, 1 },
    NPlainType{ "uchar", NBlendNumber::UINT8, 1 },
    NPlainType{ "short", NBlendNumber::INT16, 2 },
    NPlainType{ "ushort", NBlendNumber::UINT16, 2 },
    NPlainType{ "int", NBlendNumber::INT32, 4 },
    NPlainType{ "long", NBlendNumber::INT32, 4 },
    NPlainType{ "ulong", NBlendNumber::UINT32, 4 },
    NPlainType{ "float", NBlendNumber::FLOAT, 4 },
    NPlainType{ "double", NBlendNumber::DOUBLE, 8 },
    NPlainType{ "int64_t", NBlendNumber::INT64, 8 },
    NPlainType{ "uint64_t", NBlendNumber::UINT64, 8 },
    NPlainType{ "void", NBlendNumber::NONE, 0 },
};

constexpr size_t POINTER_SIZE = 8;
constexpr size_t PADDING = 4;
constexpr QByteArrayView DATA_CODE = "DATA";

template <typename T>
void Store(std::vector<quint8>& data, size_t offset, T value)
{
    qToLittleEndian(value, data.data() + offset);
}

}

NBlendBuilder::NRecord::NRecord(const NBlendBuilder& builder, const NBlendStruct& type)
    : builder(&builder)
    , type(&type)
    , data(type.size)
{
}

std::pair<const NBlendField*, size_t> NBlendBuilder::NRecord::Find(QByteArrayView field, size_t index) const
{
    const NBlendStruct* owner = this->type;
    const NBlendField* found = nullptr;
    size_t offset = 0;
    for(const QByteArray& part : field.toByteArray().split('.'))
    {
        if(found != nullptr)
        {
            owner = &this->builder->structs[this->builder->structNumbers.value(found->type)];
        }
        const auto place = owner->fields.constFind(part);
        Q_ASSERT(place != owner->fields.cend());
        found = &*place;
        offset += found->offset;
    }
    Q_ASSERT(index < found->count);
    return { found, offset + index * found->itemSize };
}

void NBlendBuilder::NRecord::Set(QByteArrayView field, double number, size_t index)
{
    const auto [found, offset] = Find(field, index);
    switch(found->number)
    {
    case NBlendNumber::FLOAT:
        Store(this->data, offset, std::bit_cast<quint32>(static_cast<float>(number)));
        break;
    case NBlendNumber::INT8:
    case NBlendNumber::UINT8:
        this->data[offset] = static_cast<quint8>(static_cast<qint64>(number));
        break;
    case NBlendNumber::INT16:
    case NBlendNumber::UINT16:
        Store(this->data, offset, static_cast<quint16>(static_cast<qint64>(number)));
        break;
    default:
        Store(this->data, offset, static_cast<quint32>(static_cast<qint64>(number)));
        break;
    }
}

void NBlendBuilder::NRecord::Set(QByteArrayView field, std::initializer_list<double> numbers)
{
    size_t index = 0;
    for(const double number : numbers)
    {
        Set(field, number, index);
        index++;
    }
}

void NBlendBuilder::NRecord::SetPointer(QByteArrayView field, quint64 pointer, size_t index)
{
    const size_t offset = Find(field, index).second;
    Store(this->data, offset, pointer);
}

void NBlendBuilder::NRecord::SetText(QByteArrayView field, const QByteArray& text)
{
    const auto [found, offset] = Find(field, 0);
    qsizetype size = std::min(text.size(), static_cast<qsizetype>(found->count) - 1);
    // Does not cut a letter into halves.
    constexpr quint8 PART_MASK = 0xC0;
    constexpr quint8 PART_BITS = 0x80;
    while(size > 0 && size < text.size() && (static_cast<quint8>(text[size]) & PART_MASK) == PART_BITS)
    {
        size--;
    }
    std::ranges::copy(text.first(size), this->data.begin() + static_cast<ptrdiff_t>(offset));
}

NBlendBuilder::NBlendBuilder(int version, QByteArrayView description)
{
    this->file.AddBytes("BLENDER-v" + QByteArray::number(version)); // 64 bits, and the smallest byte first
    ReadDescription(description);
}

void NBlendBuilder::ReadDescription(QByteArrayView description)
{
    QHash<QByteArray, size_t> typeNumbers;
    const auto getType = [this, &typeNumbers](const QByteArray& name)
    {
        const auto known = typeNumbers.constFind(name);
        const size_t number = known == typeNumbers.cend() ? this->typeNames.size() : *known;
        if(known == typeNumbers.cend())
        {
            typeNumbers.insert(name, number);
            this->typeNames.push_back(name);
            this->typeSizes.push_back(0);
        }
        return number;
    };
    QHash<QByteArray, NBlendNumber> plain;
    for(const NPlainType& type : PLAIN_TYPES)
    {
        const size_t number = getType(type.name);
        this->typeSizes[number] = type.size;
        plain.insert(type.name, type.number);
    }
    QHash<QByteArray, size_t> nameNumbers;
    for(const QByteArray& part : description.toByteArray().split('}'))
    {
        const qsizetype bracket = part.indexOf('{');
        if(bracket < 0)
        {
            continue;
        }
        NBlendStruct made;
        made.name = part.left(bracket).trimmed();
        const size_t type = getType(made.name);
        std::vector<NMember> list;
        for(const QByteArray& line : part.mid(bracket + 1).split(';'))
        {
            const QByteArray text = line.trimmed();
            const qsizetype space = text.indexOf(' ');
            if(space < 0)
            {
                continue;
            }
            const QByteArray name = text.mid(space + 1);
            NBlendField field;
            field.type = text.left(space);
            field.isPointer = name.startsWith('*');
            field.offset = made.size;
            field.number = field.isPointer ? NBlendNumber::NONE : plain.value(field.type, NBlendNumber::NONE);
            const size_t fieldType = getType(field.type);
            field.itemSize = field.isPointer ? POINTER_SIZE : this->typeSizes[fieldType];
            for(qsizetype open = name.indexOf('['); open >= 0; open = name.indexOf('[', open + 1))
            {
                field.count *= name.mid(open + 1, name.indexOf(']', open) - open - 1).toULongLong();
            }
            made.size += field.itemSize * field.count;
            const qsizetype start = name.lastIndexOf('*') + 1;
            const qsizetype end = name.indexOf('[');
            made.fields.insert(name.mid(start, end < 0 ? -1 : end - start), field);
            if(!nameNumbers.contains(name))
            {
                nameNumbers.insert(name, this->fieldNames.size());
                this->fieldNames.push_back(name);
            }
            list.push_back({ fieldType, nameNumbers.value(name) });
        }
        this->typeSizes[type] = made.size;
        this->structNumbers.insert(made.name, this->structs.size());
        this->structs.push_back(std::move(made));
        this->members.push_back(std::move(list));
    }
}

quint64 NBlendBuilder::GetPlace()
{
    constexpr quint64 STEP = 0x100;
    this->lastPlace += STEP;
    return this->lastPlace;
}

NBlendBuilder::NRecord NBlendBuilder::Make(const QByteArray& type) const
{
    Q_ASSERT(this->structNumbers.contains(type));
    return NRecord(*this, this->structs[this->structNumbers.value(type)]);
}

void NBlendBuilder::AddBlock(const QByteArray& code, quint64 place, size_t type, size_t count, std::span<const quint8> data)
{
    const size_t size = (data.size() + PADDING - 1) / PADDING * PADDING;
    this->file.AddBytes(code.isEmpty() ? DATA_CODE.toByteArray() : code.leftJustified(DATA_CODE.size(), '\0'));
    this->file.AddLe(static_cast<quint32>(size));
    this->file.AddLe(place);
    this->file.AddLe(static_cast<quint32>(type));
    this->file.AddLe(static_cast<quint32>(count));
    this->file.AddBytes(data);
    this->file.AddBytes(QByteArray(static_cast<qsizetype>(size - data.size()), '\0'));
}

void NBlendBuilder::Add(const QByteArray& code, quint64 place, const std::vector<NRecord>& records)
{
    std::vector<quint8> data;
    for(const NRecord& record : records)
    {
        data.insert(data.end(), record.data.begin(), record.data.end());
    }
    if(!records.empty())
    {
        AddBlock(code, place, this->structNumbers.value(records.front().type->name), records.size(), data);
    }
}

void NBlendBuilder::Add(const QByteArray& code, quint64 place, const NRecord& record)
{
    AddBlock(code, place, this->structNumbers.value(record.type->name), 1, record.data);
}

void NBlendBuilder::AddData(quint64 place, std::span<const quint8> data)
{
    AddBlock({}, place, 0, 1, data);
}

void NBlendBuilder::AddPointers(quint64 place, const std::vector<quint64>& pointers)
{
    NByteBuilder data;
    for(const quint64 pointer : pointers)
    {
        data.AddLe(pointer);
    }
    AddData(place, data.GetBytes());
}

std::vector<quint8> NBlendBuilder::MakeDescription() const
{
    NByteBuilder text;
    const auto addNames = [&text](const char* title, const std::vector<QByteArray>& names)
    {
        text.Pad(PADDING);
        text.AddBytes(QByteArray(title));
        text.AddLe(static_cast<quint32>(names.size()));
        for(const QByteArray& name : names)
        {
            text.AddBytes(name);
            text.AddU8(0);
        }
    };
    text.AddBytes(QByteArrayLiteral("SDNA"));
    addNames("NAME", this->fieldNames);
    addNames("TYPE", this->typeNames);
    text.Pad(PADDING);
    text.AddBytes(QByteArrayLiteral("TLEN"));
    for(const size_t size : this->typeSizes)
    {
        text.AddLe(static_cast<quint16>(size));
    }
    text.Pad(PADDING);
    text.AddBytes(QByteArrayLiteral("STRC"));
    text.AddLe(static_cast<quint32>(this->structs.size()));
    for(size_t number = 0; number < this->structs.size(); number++)
    {
        text.AddLe(static_cast<quint16>(std::ranges::find(this->typeNames, this->structs[number].name) - this->typeNames.begin()));
        text.AddLe(static_cast<quint16>(this->members[number].size()));
        for(const NMember& member : this->members[number])
        {
            text.AddLe(static_cast<quint16>(member.type));
            text.AddLe(static_cast<quint16>(member.name));
        }
    }
    const std::vector<quint8> bytes = text.GetBytes();
    return bytes;
}

QByteArray NBlendBuilder::Finish()
{
    AddBlock(QByteArrayLiteral("DNA1"), GetPlace(), 0, 1, MakeDescription());
    AddBlock(QByteArrayLiteral("ENDB"), 0, 0, 0, {});
    return QByteArray(this->file.GetBytes());
}

}
