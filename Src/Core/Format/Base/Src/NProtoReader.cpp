#include "NProtoReader.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NProtoReader::NProtoReader(const QByteArray& message)
    : parser(message)
{
}

quint64 NProtoReader::ReadNumber()
{
    constexpr unsigned GROUP_BITS = 7;
    constexpr unsigned NUMBER_BITS = 64;
    constexpr quint8 MORE = 0x80;
    quint64 number = 0;
    unsigned shift = 0;
    bool hasMore = true;
    while(hasMore)
    {
        const quint8 value = this->parser.ReadU8();
        if(shift >= NUMBER_BITS)
        {
            ThrowDamaged();
        }
        number |= static_cast<quint64>(value & ~MORE) << shift;
        shift += GROUP_BITS;
        hasMore = (value & MORE) != 0;
    }
    return number;
}

std::optional<NProtoReader::NField> NProtoReader::Next()
{
    enum class NKind : quint8
    {
        NUMBER = 0,
        FIXED_64 = 1,
        DATA = 2,
        FIXED_32 = 5
    };
    constexpr unsigned KIND_BITS = 3;
    constexpr quint64 KIND_MASK = 7;
    std::optional<NField> field;
    if(this->parser.GetLeft() == 0)
    {
        return field;
    }
    const quint64 tag = ReadNumber();
    field.emplace();
    field->number = static_cast<quint32>(tag >> KIND_BITS);
    switch(static_cast<NKind>(tag & KIND_MASK))
    {
    case NKind::NUMBER:
    {
        field->value = ReadNumber();
        break;
    }
    case NKind::FIXED_64:
    {
        field->value = this->parser.ReadLe64();
        break;
    }
    case NKind::DATA:
    {
        const quint64 size = ReadNumber();
        field->data = this->parser.ReadBytes(size);
        break;
    }
    case NKind::FIXED_32:
    {
        field->value = this->parser.ReadLe32();
        break;
    }
    default:
    {
        ThrowDamaged();
    }
    }
    return field;
}

}
