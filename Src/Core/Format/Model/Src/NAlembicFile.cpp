#include "NAlembicFile.h"

#include <QFloat16>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 DATA_BIT = 1ULL << 63; // the child is data, and not another group
constexpr quint64 KEY_SIZE = 16;         // a checksum in front of each sample
constexpr quint32 NOT_SHARED = 0xFF;     // the details follow

template <typename T>
[[nodiscard]] std::vector<double> Convert(const QByteArray& bytes)
{
    std::vector<double> numbers(static_cast<size_t>(bytes.size()) / sizeof(T));
    for(size_t index = 0; index < numbers.size(); index++)
    {
        numbers[index] = static_cast<double>(qFromLittleEndian<T>(bytes.constData() + index * sizeof(T)));
    }
    return numbers;
}

}

NAlembicFile::NAlembicFile(NFileReaderPtr file)
    : file(std::move(file))
{
    constexpr quint64 ROOT_PLACE = 8;
    constexpr size_t OBJECT_CHILD = 2;
    constexpr size_t DETAIL_CHILD = 5;
    NByteParser header(this->file->ReadBlock(ROOT_PLACE, sizeof(quint64)));
    const NChildren children = ReadGroup(header.ReadLe64());
    if(children.size() <= DETAIL_CHILD)
    {
        ThrowDamaged();
    }
    this->sharedDetails.push_back({});
    NByteParser details(ReadData(children[DETAIL_CHILD]));
    while(details.GetLeft() > 0)
    {
        const quint8 size = details.ReadU8();
        this->sharedDetails.push_back(details.ReadBytes(size));
    }
    AddChildren(children[OBJECT_CHILD], std::nullopt, 0);
}

const std::vector<NAlembicFile::NObject>& NAlembicFile::GetObjects() const
{
    return this->objects;
}

QByteArray NAlembicFile::GetDetail(const QByteArray& details, QByteArrayView key)
{
    QByteArray value;
    for(const QByteArray& pair : details.split(';'))
    {
        const qsizetype mark = pair.indexOf('=');
        if(mark >= 0 && QByteArrayView(pair).first(mark) == key)
        {
            value = pair.mid(mark + 1);
        }
    }
    return value;
}

NAlembicFile::NChildren NAlembicFile::ReadGroup(quint64 place) const
{
    NChildren children;
    if(place == 0) // an empty group
    {
        return children;
    }
    NByteParser head(this->file->ReadBlock(place, sizeof(quint64)));
    const quint64 count = head.ReadLe64();
    NGamePack::CheckCount(count, sizeof(quint64), this->file->GetSize() - place);
    NByteParser list(this->file->ReadBlock(place + sizeof(quint64), count * sizeof(quint64)));
    for(quint64 number = 0; number < count; number++)
    {
        children.push_back(list.ReadLe64());
    }
    return children;
}

QByteArray NAlembicFile::ReadData(quint64 child) const
{
    const quint64 place = child & ~DATA_BIT;
    QByteArray data;
    if((child & DATA_BIT) == 0)
    {
        ThrowDamaged();
    }
    if(place != 0)
    {
        NByteParser head(this->file->ReadBlock(place, sizeof(quint64)));
        const quint64 size = head.ReadLe64();
        if(size > NDocumentFiles::MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        data = this->file->ReadBlock(place + sizeof(quint64), size);
    }
    return data;
}

void NAlembicFile::AddChildren(quint64 place, const std::optional<size_t>& parent, int depth)
{
    constexpr int MAX_DEPTH = 200;
    constexpr qsizetype HASH_SIZE = 32; // behind the list
    const NChildren children = ReadGroup(place);
    if(children.empty() || (children.back() & DATA_BIT) == 0)
    {
        return;
    }
    const QByteArray list = ReadData(children.back());
    NByteParser parser(list.left(std::max<qsizetype>(list.size() - HASH_SIZE, 0)));
    size_t number = 1; // the first child has the properties
    while(parser.GetLeft() > 0)
    {
        NObject object;
        object.name = parser.ReadBytes(parser.ReadLe32());
        const quint8 shared = parser.ReadU8();
        if(shared == NOT_SHARED)
        {
            object.details = parser.ReadBytes(parser.ReadLe32());
        }
        else
        {
            object.details = shared < this->sharedDetails.size() ? this->sharedDetails[shared] : QByteArray();
        }
        object.parent = parent;
        if(number + 1 >= children.size() || (children[number] & DATA_BIT) != 0 || depth > MAX_DEPTH || this->objects.size() >= NGamePack::MAX_FILES / 10)
        {
            ThrowDamaged();
        }
        object.place = children[number];
        number++;
        const size_t added = this->objects.size();
        this->objects.push_back(object);
        AddChildren(object.place, added, depth + 1);
    }
}

NAlembicFile::NProperties NAlembicFile::ReadProperties(const NObject& object) const
{
    const NChildren children = ReadGroup(object.place);
    NProperties properties;
    if(!children.empty() && (children.front() & DATA_BIT) == 0)
    {
        properties = ReadPropertyList(children.front());
    }
    return properties;
}

NAlembicFile::NProperties NAlembicFile::ReadProperties(const NProperty& group) const
{
    NProperties properties;
    if(group.isGroup)
    {
        properties = ReadPropertyList(group.place);
    }
    return properties;
}

NAlembicFile::NProperties NAlembicFile::ReadPropertyList(quint64 place) const
{
    constexpr quint32 KIND_MASK = 0x3; // zero for a group
    constexpr quint32 HAS_TIMES = 0x100;
    constexpr quint32 HAS_CHANGES = 0x200;
    NProperties properties;
    const NChildren children = ReadGroup(place);
    if(children.empty() || (children.back() & DATA_BIT) == 0)
    {
        return properties;
    }
    NByteParser parser(ReadData(children.back()));
    while(parser.GetLeft() > 0)
    {
        const quint32 info = parser.ReadLe32();
        const quint32 numberSize = info >> 2 & 0x3;
        const auto readNumber = [&parser, numberSize]
        {
            const quint32 number = numberSize == 0 ? parser.ReadU8() : numberSize == 1 ? parser.ReadLe16()
                                                                                       : parser.ReadLe32();
            return number;
        };
        NProperty property;
        property.isGroup = (info & KIND_MASK) == 0;
        if(!property.isGroup)
        {
            property.kind = static_cast<NNumberKind>(info >> 4 & 0xF);
            static_cast<void>(readNumber()); // the number of samples
            if((info & HAS_CHANGES) != 0)
            {
                static_cast<void>(readNumber());
                static_cast<void>(readNumber());
            }
            if((info & HAS_TIMES) != 0)
            {
                static_cast<void>(readNumber());
            }
        }
        property.name = parser.ReadBytes(readNumber());
        const quint32 shared = info >> 20 & 0xFF;
        if(shared == NOT_SHARED)
        {
            property.details = parser.ReadBytes(readNumber());
        }
        else
        {
            property.details = shared < this->sharedDetails.size() ? this->sharedDetails[shared] : QByteArray();
        }
        if(properties.size() + 1 >= children.size() || (children[properties.size()] & DATA_BIT) != 0)
        {
            ThrowDamaged();
        }
        property.place = children[properties.size()];
        properties.push_back(std::move(property));
    }
    return properties;
}

const NAlembicFile::NProperty* NAlembicFile::Find(const NProperties& properties, QByteArrayView name)
{
    const auto found = std::ranges::find_if(properties, [name](const NProperty& property)
                                            {
                                                return property.name == name;
                                            });
    return found == properties.end() ? nullptr : &*found;
}

std::vector<double> NAlembicFile::ReadNumbers(const NProperty* property) const
{
    std::vector<double> numbers;
    const NChildren samples = property == nullptr || property->isGroup ? NChildren() : ReadGroup(property->place);
    if(samples.empty())
    {
        return numbers;
    }
    const QByteArray bytes = ReadData(samples.front()).mid(KEY_SIZE);
    switch(property->kind)
    {
    case NNumberKind::BOOL:
    case NNumberKind::UINT8:
        numbers = Convert<quint8>(bytes);
        break;
    case NNumberKind::INT8:
        numbers = Convert<qint8>(bytes);
        break;
    case NNumberKind::UINT16:
        numbers = Convert<quint16>(bytes);
        break;
    case NNumberKind::INT16:
        numbers = Convert<qint16>(bytes);
        break;
    case NNumberKind::UINT32:
        numbers = Convert<quint32>(bytes);
        break;
    case NNumberKind::INT32:
        numbers = Convert<qint32>(bytes);
        break;
    case NNumberKind::UINT64:
        numbers = Convert<quint64>(bytes);
        break;
    case NNumberKind::INT64:
        numbers = Convert<qint64>(bytes);
        break;
    case NNumberKind::HALF:
        numbers = Convert<qfloat16>(bytes);
        break;
    case NNumberKind::FLOAT:
        numbers = Convert<float>(bytes);
        break;
    case NNumberKind::DOUBLE:
        numbers = Convert<double>(bytes);
        break;
    }
    return numbers;
}

}
