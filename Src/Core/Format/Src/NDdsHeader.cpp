#include "NDdsHeader.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

QByteArray NDdsHeader::Make(const NTexture& texture)
{
    constexpr quint32 HEADER_SIZE = 124;
    constexpr quint32 HAS_SIZE_AND_FORMAT = 0x1007;
    constexpr quint32 HAS_MIPS = 0x20000;
    constexpr quint32 PIXEL_FORMAT_SIZE = 32;
    constexpr quint32 HAS_NAME = 4;
    constexpr quint32 IS_TEXTURE = 0x1000;
    constexpr quint32 HAS_MIP_CHAIN = 0x400008;
    constexpr quint32 ALL_CUBE_SIDES = 0xFE00;
    constexpr quint32 IS_COMPLEX = 8;
    constexpr quint32 FLAT = 3;
    constexpr quint32 CUBE_FLAG = 4;
    constexpr int UNUSED_FIELDS = 11;
    constexpr int MASK_FIELDS = 5;
    NByteBuilder bytes;
    bytes.AddBytes(QByteArrayLiteral("DDS "));
    bytes.AddLe<quint32>(HEADER_SIZE);
    bytes.AddLe<quint32>(HAS_SIZE_AND_FORMAT | (texture.mipCount > 1 ? HAS_MIPS : 0));
    bytes.AddLe<quint32>(texture.height);
    bytes.AddLe<quint32>(texture.width);
    bytes.AddLe<quint32>(0);
    bytes.AddLe<quint32>(1);
    bytes.AddLe<quint32>(texture.mipCount);
    for(int index = 0; index < UNUSED_FIELDS; index++)
    {
        bytes.AddLe<quint32>(0);
    }
    bytes.AddLe<quint32>(PIXEL_FORMAT_SIZE);
    bytes.AddLe<quint32>(HAS_NAME);
    bytes.AddBytes(QByteArrayLiteral("DX10"));
    for(int index = 0; index < MASK_FIELDS; index++)
    {
        bytes.AddLe<quint32>(0);
    }
    bytes.AddLe<quint32>(IS_TEXTURE | (texture.mipCount > 1 ? HAS_MIP_CHAIN : 0) | (texture.isCube ? IS_COMPLEX : 0));
    bytes.AddLe<quint32>(texture.isCube ? ALL_CUBE_SIDES : 0);
    bytes.AddLe<quint32>(0);
    bytes.AddLe<quint32>(0);
    bytes.AddLe<quint32>(0);
    // The extended header, which can name every format
    bytes.AddLe<quint32>(texture.format);
    bytes.AddLe<quint32>(FLAT);
    bytes.AddLe<quint32>(texture.isCube ? CUBE_FLAG : 0);
    bytes.AddLe<quint32>(1);
    bytes.AddLe<quint32>(0);
    const std::vector<quint8>& data = bytes.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

}
