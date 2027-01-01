#include "NReparsePoint.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

quint32 NReparsePoint::GetTag(const QByteArray& data)
{
    return data.size() >= static_cast<qsizetype>(sizeof(quint32)) ? qFromLittleEndian<quint32>(data.constData()) : 0;
}

bool NReparsePoint::IsLink(quint32 tag)
{
    return tag == SYMLINK || tag == JUNCTION || tag == UNIX_SYMLINK;
}

bool NReparsePoint::IsDevice(quint32 tag)
{
    constexpr std::array<quint32, 4> DEVICES{ 0x80000023, 0x80000024, 0x80000025, 0x80000026 };
    const bool isDevice = std::ranges::find(DEVICES, tag) != DEVICES.end();
    return isDevice;
}

QString NReparsePoint::ReadTarget(const QByteArray& data)
{
    constexpr quint64 HEADER_SIZE = 8;
    const quint32 tag = GetTag(data);
    NByteParser parser(data);
    parser.Skip(HEADER_SIZE);
    if(tag == UNIX_SYMLINK)
    {
        parser.Skip(sizeof(quint32)); // version
        return QString::fromUtf8(parser.ReadBytes(parser.GetLeft()));
    }
    const quint16 fullOffset = parser.ReadLe16();
    const quint16 fullSize = parser.ReadLe16();
    const quint16 shownOffset = parser.ReadLe16();
    const quint16 shownSize = parser.ReadLe16();
    const quint64 textStart = parser.GetPos() + (tag == SYMLINK ? sizeof(quint32) : 0);
    parser.Seek(textStart + (shownSize > 0 ? shownOffset : fullOffset));
    QString target = NNameDecoder::DecodeUtf16(parser.ReadBytes(shownSize > 0 ? shownSize : fullSize));
    target.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return target;
}

}
