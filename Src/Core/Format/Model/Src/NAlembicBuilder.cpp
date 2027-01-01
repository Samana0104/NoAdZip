#include "NAlembicBuilder.h"

#include <QCryptographicHash>

namespace NoAdZip
{

namespace
{

constexpr quint64 DATA_BIT = 1ULL << 63;
constexpr quint32 NOT_SHARED = 0xFF; // the details follow
constexpr quint32 KIND_VALUE = 1;
constexpr quint32 KIND_LIST = 2;
constexpr quint32 HAS_LONG_NUMBERS = 2 << 2;
constexpr int NUMBER_SHIFT = 4;
constexpr quint32 HAS_SAME_SIZE = 0x400;
constexpr quint32 IS_CONSTANT = 0x800;
constexpr int WIDTH_SHIFT = 12;
constexpr int DETAILS_SHIFT = 20;
constexpr size_t ROOT_PLACE = 8;

[[nodiscard]] QByteArray GetHash(const std::vector<quint8>& bytes, QCryptographicHash::Algorithm method)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(bytes), method);
    return hash;
}

}

NAlembicBuilder::NAlembicBuilder()
{
    this->file.AddBytes(NAlembicFile::MAGIC.toByteArray());
    this->file.AddU8(0xFF); // the file is complete
    this->file.AddBe(quint16{ 1 });
    this->file.AddLe(quint64{ 0 }); // the root, which is written last
}

quint64 NAlembicBuilder::AddData(const std::vector<quint8>& bytes)
{
    quint64 place = 0;
    if(!bytes.empty())
    {
        place = this->file.GetBytes().size();
        this->file.AddLe(static_cast<quint64>(bytes.size()));
        this->file.AddBytes(bytes);
    }
    return place | DATA_BIT;
}

quint64 NAlembicBuilder::AddChildren(const std::vector<quint64>& children)
{
    quint64 place = 0;
    if(!children.empty())
    {
        place = this->file.GetBytes().size();
        this->file.AddLe(static_cast<quint64>(children.size()));
        for(const quint64 child : children)
        {
            this->file.AddLe(child);
        }
    }
    return place;
}

NAlembicBuilder::NProperty NAlembicBuilder::AddSample(const QByteArray& name, const QByteArray& details, const std::vector<quint8>& bytes, NAlembicFile::NNumberKind kind, quint32 width, bool isList)
{
    NByteBuilder sample;
    sample.AddBytes(GetHash(bytes, QCryptographicHash::Md5));
    sample.AddBytes(bytes);
    std::vector<quint64> children{ AddData(sample.GetBytes()) };
    if(isList)
    {
        children.push_back(AddData({})); // the size of simple lists follows from their data
    }
    const quint32 info = (isList ? KIND_LIST : KIND_VALUE) | static_cast<quint32>(kind) << NUMBER_SHIFT | HAS_SAME_SIZE | IS_CONSTANT | width << WIDTH_SHIFT;
    return { name, details, info, AddChildren(children) };
}

quint64 NAlembicBuilder::AddPropertyList(const std::vector<NProperty>& properties)
{
    if(properties.empty())
    {
        return 0;
    }
    std::vector<quint64> children;
    NByteBuilder list;
    for(const NProperty& property : properties)
    {
        list.AddLe(property.info | HAS_LONG_NUMBERS | (property.details.isEmpty() ? 0 : NOT_SHARED) << DETAILS_SHIFT);
        if(property.info != 0)
        {
            list.AddLe(quint32{ 1 }); // samples
        }
        list.AddLe(static_cast<quint32>(property.name.size()));
        list.AddBytes(property.name);
        if(!property.details.isEmpty())
        {
            list.AddLe(static_cast<quint32>(property.details.size()));
            list.AddBytes(property.details);
        }
        children.push_back(property.place);
    }
    children.push_back(AddData(list.GetBytes()));
    const quint64 place = AddChildren(children);
    return place;
}

NAlembicBuilder::NProperty NAlembicBuilder::AddGroup(const QByteArray& name, const QByteArray& details, const std::vector<NProperty>& properties)
{
    return { name, details, 0, AddPropertyList(properties) };
}

NAlembicBuilder::NObject NAlembicBuilder::AddObject(const QByteArray& name, const QByteArray& details, const std::vector<NProperty>& properties, const std::vector<NObject>& objects)
{
    std::vector<quint64> children{ AddPropertyList(properties) };
    NByteBuilder list;
    NByteBuilder places; // different for each object
    places.AddLe(children.front());
    for(const NObject& object : objects)
    {
        list.AddLe(static_cast<quint32>(object.name.size()));
        list.AddBytes(object.name);
        list.AddU8(static_cast<quint8>(NOT_SHARED));
        list.AddLe(static_cast<quint32>(object.details.size()));
        list.AddBytes(object.details);
        children.push_back(object.place);
        places.AddLe(object.place);
    }
    list.AddBytes(GetHash(places.GetBytes(), QCryptographicHash::Sha256));
    children.push_back(AddData(list.GetBytes()));
    return { name, details, AddChildren(children) };
}

QByteArray NAlembicBuilder::Finish(const std::vector<NObject>& objects)
{
    constexpr quint32 LIBRARY_VERSION = 10800;
    constexpr double SECONDS_PER_SAMPLE = 1;
    const NObject top = AddObject({}, {}, {}, objects);
    NByteBuilder version;
    version.AddLe(quint32{ 0 });
    NByteBuilder library;
    library.AddLe(LIBRARY_VERSION);
    NByteBuilder times; // only one: a sample each second, starting at 0
    times.AddLe(quint32{ 1 });
    times.AddLe(std::bit_cast<quint64>(SECONDS_PER_SAMPLE));
    times.AddLe(quint32{ 1 });
    times.AddLe(quint64{ 0 });
    NByteBuilder details;
    details.AddBytes(QByteArrayLiteral("_ai_AlembicVersion=Alembic 1.8.0"));
    std::vector<quint64> children{ AddData(version.GetBytes()), AddData(library.GetBytes()), top.place };
    children.push_back(AddData(details.GetBytes()));
    children.push_back(AddData(times.GetBytes()));
    children.push_back(AddData({})); // no shared details
    NByteBuilder root;
    root.AddLe(AddChildren(children));
    this->file.SetBytes(ROOT_PLACE, root.GetBytes());
    return QByteArray(this->file.GetBytes());
}

}
