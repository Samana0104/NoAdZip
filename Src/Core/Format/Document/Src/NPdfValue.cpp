#include "NPdfValue.h"

namespace NoAdZip
{

NPdfValue::NPdfValue(const NPdfKind kind, const double number)
    : kind(kind)
    , number(number)
{
}

NPdfValue::NPdfValue(const NPdfKind kind, QByteArray bytes)
    : kind(kind)
    , bytes(std::move(bytes))
{
}

NPdfValue::NPdfValue(const NPdfKind kind, std::vector<NPdfValue> items)
    : kind(kind)
    , items(std::make_shared<const std::vector<NPdfValue>>(std::move(items)))
{
}

NPdfValue NPdfValue::MakeLink(const quint32 object, const quint32 generation)
{
    NPdfValue link(NPdfKind::LINK, static_cast<double>(object));
    link.generation = generation;
    return link;
}

NPdfKind NPdfValue::GetKind() const
{
    return this->kind;
}

bool NPdfValue::IsName(const QByteArrayView name) const
{
    return this->kind == NPdfKind::NAME && this->bytes == name;
}

bool NPdfValue::IsWord(const QByteArrayView word) const
{
    return this->kind == NPdfKind::WORD && this->bytes == word;
}

bool NPdfValue::IsTrue() const
{
    return this->kind == NPdfKind::TRUTH && this->number != 0;
}

double NPdfValue::GetNumber(const double other) const
{
    return this->kind == NPdfKind::NUMBER ? this->number : other;
}

qint64 NPdfValue::GetInteger(const qint64 other) const
{
    constexpr double LIMIT = 9.0e15; // whole numbers are exact up to here
    return this->kind == NPdfKind::NUMBER ? static_cast<qint64>(std::clamp(this->number, -LIMIT, LIMIT)) : other;
}

quint32 NPdfValue::GetObject() const
{
    return this->kind == NPdfKind::LINK ? static_cast<quint32>(this->number) : 0;
}

quint32 NPdfValue::GetGeneration() const
{
    return this->generation;
}

const QByteArray& NPdfValue::GetBytes() const&
{
    return this->bytes;
}

QByteArray NPdfValue::GetBytes() const&&
{
    return this->bytes;
}

std::span<const NPdfValue> NPdfValue::GetItems() const&
{
    return this->items == nullptr ? std::span<const NPdfValue>() : std::span<const NPdfValue>(*this->items);
}

const NPdfValue& NPdfValue::Get(const QByteArrayView name) const&
{
    static const NPdfValue NOTHING;
    const NPdfValue* found = &NOTHING;
    if(this->kind == NPdfKind::MAP)
    {
        const std::span<const NPdfValue> values = GetItems();
        for(size_t index = 0; index + 1 < values.size(); index += 2)
        {
            if(values[index].IsName(name))
            {
                found = &values[index + 1];
                break;
            }
        }
    }
    return *found;
}

NPdfValue NPdfValue::Get(const QByteArrayView name) const&&
{
    const NPdfValue& map = *this;
    return map.Get(name);
}

}
