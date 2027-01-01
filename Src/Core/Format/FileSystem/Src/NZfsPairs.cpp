#include "NZfsPairs.h"

namespace NoAdZip
{

namespace
{

constexpr size_t TEXT_UNIT = 4;
constexpr quint32 MEMORY_UNIT = 8;
constexpr quint32 LIST_SIZE = 24; // in memory

[[nodiscard]] QByteArray MakeText(const QByteArray& text)
{
    NByteBuilder out;
    out.AddBe(static_cast<quint32>(text.size()));
    out.AddBytes(text);
    out.Pad(TEXT_UNIT);
    return QByteArray(out.GetBytes());
}

[[nodiscard]] constexpr quint32 AlignUp(quint32 size)
{
    return (size + MEMORY_UNIT - 1) / MEMORY_UNIT * MEMORY_UNIT;
}

}

void NZfsPairs::AddPair(const QByteArray& name, quint32 type, const QByteArray& value, quint32 memorySize)
{
    constexpr quint32 PAIR_SIZE = 16; // in memory, without the name
    constexpr quint32 FIELDS_SIZE = 4 * sizeof(quint32);
    const QByteArray nameField = MakeText(name);
    this->pairs.AddBe(FIELDS_SIZE + static_cast<quint32>(nameField.size() + value.size()));
    this->pairs.AddBe(AlignUp(PAIR_SIZE + static_cast<quint32>(name.size()) + 1) + AlignUp(memorySize));
    this->pairs.AddBytes(nameField);
    this->pairs.AddBe(type);
    this->pairs.AddBe(quint32{ 1 }); // values
    this->pairs.AddBytes(value);
}

void NZfsPairs::Add(const QByteArray& name, quint64 value)
{
    constexpr quint32 NUMBER = 8;
    NByteBuilder out;
    out.AddBe(value);
    AddPair(name, NUMBER, QByteArray(out.GetBytes()), sizeof(value));
}

void NZfsPairs::AddText(const QByteArray& name, const QByteArray& text)
{
    constexpr quint32 TEXT = 9;
    AddPair(name, TEXT, MakeText(text), static_cast<quint32>(text.size()) + 1);
}

void NZfsPairs::AddList(const QByteArray& name, const NZfsPairs& list)
{
    constexpr quint32 LIST = 19;
    AddPair(name, LIST, list.GetBody(), LIST_SIZE);
}

void NZfsPairs::AddArray(const QByteArray& name, const NZfsPairs& list)
{
    constexpr quint32 LIST_ARRAY = 20;
    AddPair(name, LIST_ARRAY, list.GetBody(), LIST_SIZE + sizeof(quint64));
}

QByteArray NZfsPairs::GetBody() const
{
    constexpr quint32 HAS_UNIQUE_NAMES = 1;
    NByteBuilder out;
    out.AddBe(quint32{ 0 }); // version
    out.AddBe(HAS_UNIQUE_NAMES);
    out.AddBytes(this->pairs.GetBytes());
    out.AddBe(quint64{ 0 });
    return QByteArray(out.GetBytes());
}

QByteArray NZfsPairs::Finish() const
{
    const QByteArray start = QByteArrayLiteral("\x01\x01\x00\x00"); // the encoding of the numbers, and the system that wrote them
    return start + GetBody();
}

}
