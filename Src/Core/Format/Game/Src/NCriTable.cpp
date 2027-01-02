#include "NCriTable.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BASE = 8; // All places count from behind the mark and the size.

}

NCriTable::NCriTable(QByteArray newData)
    : data(newData.startsWith(QByteArrayView(MARK)) ? std::move(newData) : Decrypt(std::move(newData)))
{
    constexpr quint8 HAS_NAME = 0x10;
    constexpr quint8 IS_SAME = 0x20;
    constexpr quint8 IS_IN_ROW = 0x40;
    constexpr quint8 KIND_MASK = 0x0F;
    NByteParser parser(this->data);
    if(parser.ReadBytes(4) != MARK)
    {
        ThrowDamaged();
    }
    parser.Skip(sizeof(quint32)); // the size
    parser.Skip(sizeof(quint16)); // the version
    this->rowsOffset = BASE + parser.ReadBe16();
    this->textsOffset = BASE + parser.ReadBe32();
    this->bytesOffset = BASE + parser.ReadBe32();
    parser.Skip(sizeof(quint32)); // the name of the table
    const quint16 columnCount = parser.ReadBe16();
    this->rowSize = parser.ReadBe16();
    this->rowCount = parser.ReadBe32();
    quint64 rowOffset = 0;
    for(quint16 index = 0; index < columnCount; index++)
    {
        const quint8 fields = parser.ReadU8();
        const QByteArray name = (fields & HAS_NAME) != 0 ? ReadText(parser.ReadBe32()) : QByteArray();
        NColumn column;
        column.kind = static_cast<NKind>(fields & KIND_MASK);
        const size_t size = GetSize(column.kind);
        if((fields & IS_SAME) != 0)
        {
            column.isSame = true;
            column.offset = parser.GetPos();
            parser.Skip(size);
            this->columns.insert(name, column);
        }
        else if((fields & IS_IN_ROW) != 0)
        {
            column.offset = rowOffset;
            rowOffset += size;
            this->columns.insert(name, column);
        }
    }
    if(rowOffset > this->rowSize)
    {
        ThrowDamaged();
    }
    NGamePack::CheckCount(this->rowCount, std::max<quint64>(this->rowSize, 1), static_cast<quint64>(this->data.size()));
}

size_t NCriTable::GetSize(NKind kind)
{
    switch(kind)
    {
    case NKind::U8:
    case NKind::S8:
        return sizeof(quint8);
    case NKind::U16:
    case NKind::S16:
        return sizeof(quint16);
    case NKind::U32:
    case NKind::S32:
    case NKind::FLOAT:
    case NKind::TEXT:
        return sizeof(quint32);
    case NKind::U64:
    case NKind::S64:
    case NKind::BYTES:
        return sizeof(quint64);
    }
    ThrowDamaged();
}

// Some games hide the names of their files with numbers that are always the same.
QByteArray NCriTable::Decrypt(QByteArray data)
{
    constexpr quint32 START = 0x655F;
    constexpr quint32 FACTOR = 0x4115;
    quint32 mask = START;
    for(char& byte : data)
    {
        byte = static_cast<char>(static_cast<quint8>(byte) ^ static_cast<quint8>(mask));
        mask *= FACTOR;
    }
    return data;
}

const quint8* NCriTable::Get(quint64 offset, quint64 size) const
{
    const quint64 available = static_cast<quint64>(this->data.size());
    if(offset > available || size > available - offset)
    {
        ThrowDamaged();
    }
    return reinterpret_cast<const quint8*>(this->data.constData()) + offset;
}

QByteArray NCriTable::ReadText(quint64 offset) const
{
    const quint64 start = this->textsOffset + offset;
    static_cast<void>(Get(start, 1));
    const qsizetype end = this->data.indexOf('\0', static_cast<qsizetype>(start));
    const QByteArray text = this->data.sliced(static_cast<qsizetype>(start), (end < 0 ? this->data.size() : end) - static_cast<qsizetype>(start));
    return text == "<NULL>" ? QByteArray() : text;
}

std::optional<std::pair<NCriTable::NKind, quint64>> NCriTable::Find(quint32 row, const QByteArray& name) const
{
    const auto column = this->columns.constFind(name);
    if(column == this->columns.constEnd() || row >= this->rowCount)
    {
        return std::nullopt;
    }
    const quint64 offset = column->isSame ? column->offset : this->rowsOffset + quint64{ row } * this->rowSize + column->offset;
    return std::pair(column->kind, offset);
}

quint32 NCriTable::GetRowCount() const
{
    return this->rowCount;
}

QList<QByteArray> NCriTable::GetNames() const
{
    QList<QByteArray> names = this->columns.keys();
    std::ranges::sort(names);
    return names;
}

std::optional<quint64> NCriTable::FindNumber(quint32 row, const QByteArray& name) const
{
    const std::optional<std::pair<NKind, quint64>> place = Find(row, name);
    if(!place || place->first >= NKind::FLOAT)
    {
        return std::nullopt;
    }
    const size_t size = GetSize(place->first);
    quint64 number = 0;
    for(const quint8 byte : std::span(Get(place->second, size), size))
    {
        number = number << 8 | byte;
    }
    return number;
}

QByteArray NCriTable::GetText(quint32 row, const QByteArray& name) const
{
    const std::optional<std::pair<NKind, quint64>> place = Find(row, name);
    const QByteArray text = place && place->first == NKind::TEXT ? ReadText(qFromBigEndian<quint32>(Get(place->second, sizeof(quint32)))) : QByteArray();
    return text;
}

NExtent NCriTable::GetBytes(quint32 row, const QByteArray& name) const
{
    const std::optional<std::pair<NKind, quint64>> place = Find(row, name);
    NExtent bytes;
    if(place && place->first == NKind::BYTES)
    {
        const quint8* const fields = Get(place->second, sizeof(quint64));
        bytes = { this->bytesOffset + qFromBigEndian<quint32>(fields), qFromBigEndian<quint32>(fields + sizeof(quint32)) };
        static_cast<void>(Get(bytes.offset, bytes.size));
    }
    return bytes;
}

}
