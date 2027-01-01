#include "NApfsObject.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

quint64 NApfsObject::GetChecksum(std::span<const quint8> data)
{
    constexpr quint64 MODULUS = 0xFFFFFFFF;
    constexpr int HALF_BITS = 32;
    quint64 low = 0;
    quint64 high = 0;
    for(size_t pos = 0; pos + sizeof(quint32) <= data.size(); pos += sizeof(quint32))
    {
        low = (low + qFromLittleEndian<quint32>(data.data() + pos)) % MODULUS;
        high = (high + low) % MODULUS;
    }
    const quint64 first = MODULUS - (low + high) % MODULUS;
    const quint64 second = MODULUS - (low + first) % MODULUS;
    return second << HALF_BITS | first;
}

bool NApfsObject::HasGoodChecksum(const QByteArray& block)
{
    if(block.size() < static_cast<qsizetype>(HEADER_SIZE))
    {
        return false;
    }
    const std::span bytes(reinterpret_cast<const quint8*>(block.constData()), static_cast<size_t>(block.size()));
    const quint64 expected = qFromLittleEndian<quint64>(bytes.data());
    return expected == GetChecksum(bytes.subspan(sizeof(quint64)));
}

NApfsObject::NBytes NApfsObject::Make(quint64 id, quint32 type, quint32 subtype, const NBytes& content)
{
    NByteBuilder out;
    out.AddLe(quint64{ 0 }); // the checksum
    out.AddLe(id);
    out.AddLe(TRANSACTION);
    out.AddLe(type);
    out.AddLe(subtype);
    out.AddBytes(content);
    out.Pad(BLOCK_SIZE);
    NBytes block = out.GetBytes();
    qToLittleEndian(GetChecksum(std::span(block).subspan(sizeof(quint64))), block.data());
    return block;
}

}
