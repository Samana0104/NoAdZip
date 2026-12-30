#include "NByteParser.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

NByteParser::NByteParser(QByteArray data)
    : data(std::move(data))
{
}

quint8 NByteParser::ReadU8()
{
    const char* bytes = Take(sizeof(quint8));
    return static_cast<quint8>(*bytes);
}

quint16 NByteParser::ReadLe16()
{
    const quint16 value = qFromLittleEndian<quint16>(Take(sizeof(quint16)));
    return value;
}

quint32 NByteParser::ReadLe32()
{
    const quint32 value = qFromLittleEndian<quint32>(Take(sizeof(quint32)));
    return value;
}

quint64 NByteParser::ReadLe64()
{
    const quint64 value = qFromLittleEndian<quint64>(Take(sizeof(quint64)));
    return value;
}

quint16 NByteParser::ReadBe16()
{
    const quint16 value = qFromBigEndian<quint16>(Take(sizeof(quint16)));
    return value;
}

quint32 NByteParser::ReadBe32()
{
    const quint32 value = qFromBigEndian<quint32>(Take(sizeof(quint32)));
    return value;
}

quint64 NByteParser::ReadBe64()
{
    const quint64 value = qFromBigEndian<quint64>(Take(sizeof(quint64)));
    return value;
}

QByteArray NByteParser::ReadBytes(quint64 size)
{
    const char* bytes = Take(size);
    return QByteArray(bytes, static_cast<qsizetype>(size));
}

QByteArray NByteParser::ReadCString()
{
    const qsizetype end = this->data.indexOf('\0', static_cast<qsizetype>(this->pos));
    if(end < 0)
    {
        ThrowDamaged();
    }
    const QByteArray text = ReadBytes(static_cast<quint64>(end) - this->pos);
    Skip(1);
    return text;
}

void NByteParser::Skip(quint64 size)
{
    Take(size);
}

void NByteParser::Seek(quint64 newPos)
{
    if(newPos > static_cast<quint64>(this->data.size()))
    {
        ThrowDamaged();
    }
    this->pos = newPos;
}

quint64 NByteParser::GetPos() const
{
    return this->pos;
}

quint64 NByteParser::GetLeft() const
{
    return static_cast<quint64>(this->data.size()) - this->pos;
}

const char* NByteParser::Take(quint64 size)
{
    if(size > GetLeft())
    {
        ThrowDamaged();
    }
    const char* bytes = this->data.constData() + this->pos;
    this->pos += size;
    return bytes;
}

}
