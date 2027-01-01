#include "NVideoParts.h"

#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 OBJECT_HEADER = 24;
constexpr quint64 GUID_SIZE = 16;
constexpr quint64 DATA_HEADER = 50;
constexpr quint64 FILE_PROPERTIES_SIZE = 104;
constexpr quint32 MAX_PACKET = 16 * 1024 * 1024;

[[nodiscard]] quint32 ReadField(NByteParser& parser, const quint8 code)
{
    quint32 value = 0;
    switch(code & 3)
    {
    case 1:
        value = parser.ReadU8();
        break;
    case 2:
        value = parser.ReadLe16();
        break;
    case 3:
        value = parser.ReadLe32();
        break;
    default:
        break;
    }
    return value;
}

void ReadPacket(NVideoParts& parts, const quint64 start, const QByteArray& packet)
{
    constexpr quint8 HAS_CORRECTION = 0x80;
    constexpr quint8 MULTIPLE = 1;
    constexpr quint8 STREAM_MASK = 0x7F;
    NByteParser parser(packet);
    quint8 flags = parser.ReadU8();
    if(flags & HAS_CORRECTION)
    {
        parser.Skip(flags & 0x0F);
        flags = parser.ReadU8();
    }
    const quint8 fields = parser.ReadU8();
    const quint32 length = ReadField(parser, flags >> 5);
    static_cast<void>(ReadField(parser, flags >> 1)); // sequence
    const quint32 padding = ReadField(parser, flags >> 3);
    parser.Skip(6); // send time and duration
    const quint64 size = length ? length : packet.size();
    if(size > static_cast<quint64>(packet.size()) || padding > size)
    {
        ThrowDamaged();
    }
    const quint64 end = size - padding;
    const quint8 control = flags & MULTIPLE ? parser.ReadU8() : 1;
    const quint8 count = control & 0x3F;
    for(quint8 index = 0; index < count; index++)
    {
        const quint8 stream = parser.ReadU8() & STREAM_MASK;
        static_cast<void>(ReadField(parser, fields >> 4)); // media object
        static_cast<void>(ReadField(parser, fields >> 2)); // offset
        parser.Skip(ReadField(parser, fields));
        const quint64 bytes = flags & MULTIPLE ? ReadField(parser, control >> 6) : end - parser.GetPos();
        if(!stream || parser.GetPos() > end || bytes > end - parser.GetPos())
        {
            ThrowDamaged();
        }
        parts.Add(QStringLiteral("stream-%1").arg(stream), start + parser.GetPos(), bytes);
        parser.Skip(bytes);
    }
    if(!count || parser.GetPos() != end)
    {
        ThrowDamaged();
    }
}

}

void NVideoParts::ReadAsf()
{
    const QByteArray properties = QByteArray::fromHex("a1dcab8c47a9cf118ee400c00c205365");
    const QByteArray data = QByteArray::fromHex("3626b2758e66cf11a6d900aa0062ce6c");
    NByteParser head(this->file->ReadBlock(0, OBJECT_HEADER + 6));
    head.Skip(GUID_SIZE);
    const quint64 end = head.ReadLe64();
    const quint32 objects = head.ReadLe32();
    head.Skip(2);
    quint64 pos = head.GetPos();
    quint32 packet = 0;
    if(end > this->file->GetSize())
    {
        ThrowDamaged();
    }
    for(quint32 index = 0; index < objects; index++)
    {
        NByteParser object(this->file->ReadBlock(pos, OBJECT_HEADER));
        const QByteArray key = object.ReadBytes(GUID_SIZE);
        const quint64 size = object.ReadLe64();
        if(pos > end || size < OBJECT_HEADER || size > end - pos)
        {
            ThrowDamaged();
        }
        if(key == properties)
        {
            if(size < FILE_PROPERTIES_SIZE)
            {
                ThrowDamaged();
            }
            NByteParser fields(this->file->ReadBlock(pos + FILE_PROPERTIES_SIZE - 12, 8));
            packet = fields.ReadLe32();
            if(packet != fields.ReadLe32() || !packet || packet > MAX_PACKET)
            {
                ThrowUnsupported(QStringLiteral("ASF packet size"));
            }
        }
        pos += size;
    }
    if(!packet || pos != end)
    {
        ThrowDamaged();
    }
    while(pos < this->file->GetSize())
    {
        NByteParser object(this->file->ReadBlock(pos, OBJECT_HEADER));
        const QByteArray key = object.ReadBytes(GUID_SIZE);
        const quint64 size = object.ReadLe64();
        if(size < OBJECT_HEADER || size > this->file->GetSize() - pos)
        {
            ThrowDamaged();
        }
        if(key == data)
        {
            if(size < DATA_HEADER || (size - DATA_HEADER) % packet)
            {
                ThrowDamaged();
            }
            for(quint64 offset = DATA_HEADER; offset < size; offset += packet)
            {
                ReadPacket(*this, pos + offset, this->file->ReadBlock(pos + offset, packet));
            }
        }
        pos += size;
    }
}

}
