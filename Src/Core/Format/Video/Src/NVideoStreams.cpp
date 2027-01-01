#include "NVideoParts.h"

#include <QtEndian>

#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr int TS_SIZE = 188;
constexpr int M2TS_SIZE = 192;
constexpr int FEC_SIZE = 204;
constexpr quint8 SYNC = 0x47;
constexpr quint8 VIDEO_TAG = 9;
constexpr quint8 AUDIO_TAG = 8;

[[nodiscard]] quint32 ReadBe24(NByteParser& parser)
{
    const quint32 high = parser.ReadU8();
    const quint32 value = (high << 16) | parser.ReadBe16();
    return value;
}

}

void NVideoParts::ReadTransport()
{
    constexpr int BATCH = 4096;
    const QByteArray head = this->file->Peek(0, FEC_SIZE * 3);
    int stride = 0;
    int prefix = 0;
    for(const int size : { TS_SIZE, M2TS_SIZE, FEC_SIZE })
    {
        const int skip = size == M2TS_SIZE ? 4 : 0;
        if(head.size() >= 3 * size && this->file->GetSize() % size == 0
           && head[skip] == SYNC && head[skip + size] == SYNC && head[skip + 2 * size] == SYNC)
        {
            stride = size;
            prefix = skip;
            break;
        }
    }
    if(!stride)
    {
        ThrowDamaged();
    }
    constexpr quint16 PID_MASK = 0x1FFF;
    QHash<quint16, QString> names;
    quint64 pos = 0;
    while(pos < this->file->GetSize())
    {
        const QByteArray block = this->file->ReadBlock(pos, std::min<quint64>(this->file->GetSize() - pos, BATCH * stride));
        for(qsizetype offset = 0; offset < block.size(); offset += stride)
        {
            const char* packet = block.constData() + offset + prefix;
            if(packet[0] != SYNC || !(packet[3] & 0x30))
            {
                ThrowDamaged();
            }
            const quint16 pid = qFromBigEndian<quint16>(packet + 1) & PID_MASK;
            if(!names.contains(pid))
            {
                names.insert(pid, QStringLiteral("pid-%1").arg(pid));
            }
            // Preserve complete packets, including timestamps, adaptation fields and error correction.
            Add(names.value(pid), pos + offset, stride);
        }
        pos += block.size();
    }
}

void NVideoParts::ReadProgram()
{
    constexpr quint8 END = 0xB9;
    constexpr quint8 PACK = 0xBA;
    constexpr quint8 PRIVATE_STREAM = 0xBD;
    constexpr quint8 AUDIO = 0xC0;
    constexpr quint8 VIDEO = 0xE0;
    constexpr quint8 LAST_VIDEO = 0xEF;
    quint64 pos = 0;
    while(pos < this->file->GetSize())
    {
        NByteParser header(this->file->Peek(pos, 16));
        if(ReadBe24(header) != 1)
        {
            ThrowDamaged();
        }
        const quint8 id = header.ReadU8();
        if(id == END)
        {
            pos += 4;
            continue;
        }
        if(id == PACK)
        {
            const quint8 version = header.ReadU8();
            if((version & 0xC0) == 0x40)
            {
                header.Skip(8);
                pos += 14 + (header.ReadU8() & 7);
            }
            else if((version & 0xF0) == 0x20)
            {
                pos += 12;
            }
            else
            {
                ThrowDamaged();
            }
        }
        else
        {
            const quint64 length = header.ReadBe16();
            const quint64 size = length + header.GetPos();
            if(id == PRIVATE_STREAM || (id >= AUDIO && id <= LAST_VIDEO))
            {
                const QString category = id == PRIVATE_STREAM ? QStringLiteral("private") : id >= VIDEO ? QStringLiteral("video") : QStringLiteral("audio");
                Add(QStringLiteral("%1-pes-%2").arg(category).arg(id), pos, size);
            }
            pos += size;
        }
        if(pos > this->file->GetSize())
        {
            ThrowDamaged();
        }
    }
}

void NVideoParts::ReadFlash()
{
    constexpr quint64 HEADER = 11;
    constexpr quint64 PREVIOUS = 4;
    NByteParser fileHead(this->file->ReadBlock(0, 9));
    fileHead.Skip(5);
    quint64 pos = fileHead.ReadBe32();
    if(pos < 9)
    {
        ThrowDamaged();
    }
    quint32 previous = 0;
    while(true)
    {
        NByteParser tag(this->file->Peek(pos, PREVIOUS + HEADER));
        if(tag.ReadBe32() != previous)
        {
            ThrowDamaged();
        }
        pos += PREVIOUS;
        if(pos == this->file->GetSize())
        {
            break;
        }
        const quint8 type = tag.ReadU8() & 0x1F;
        const quint32 size = ReadBe24(tag);
        tag.Skip(7);
        const QString name = type == VIDEO_TAG ? QStringLiteral("video") : type == AUDIO_TAG ? QStringLiteral("audio") : QStringLiteral("metadata");
        Add(name, pos + HEADER, size);
        previous = HEADER + size;
        pos += previous;
    }
}

void NVideoParts::ReadOgg()
{
    constexpr quint64 PAGE_HEADER = 27;
    quint64 pos = 0;
    while(pos < this->file->GetSize())
    {
        NByteParser page(this->file->ReadBlock(pos, PAGE_HEADER));
        if(page.ReadBytes(5) != QByteArrayLiteral("OggS\0"))
        {
            ThrowDamaged();
        }
        page.Skip(9);
        const quint32 serial = page.ReadLe32();
        page.Skip(8);
        const quint8 count = page.ReadU8();
        quint64 size = PAGE_HEADER + count;
        for(const quint8 length : this->file->ReadBlock(pos + PAGE_HEADER, count))
        {
            size += length;
        }
        Add(QStringLiteral("ogg-%1").arg(serial), pos, size);
        pos += size;
    }
}

void NVideoParts::ReadIvf()
{
    constexpr quint64 HEADER = 32;
    constexpr quint64 FRAME_HEADER = 12;
    NByteParser head(this->file->ReadBlock(0, HEADER));
    head.Skip(4);
    if(head.ReadLe16() != 0)
    {
        ThrowUnsupported(QStringLiteral("IVF version"));
    }
    quint64 pos = head.ReadLe16();
    head.Skip(4);
    if(pos < HEADER || !head.ReadLe16() || !head.ReadLe16())
    {
        ThrowDamaged();
    }
    while(pos < this->file->GetSize())
    {
        NByteParser frame(this->file->ReadBlock(pos, FRAME_HEADER));
        const quint32 size = frame.ReadLe32();
        Add(QStringLiteral("video"), pos + FRAME_HEADER, size);
        pos += FRAME_HEADER + size;
    }
}

void NVideoParts::ReadMxf()
{
    constexpr quint64 KEY_SIZE = 16;
    const QByteArray essence = QByteArray::fromHex("0D010301");
    quint64 pos = 0;
    while(pos < this->file->GetSize())
    {
        NByteParser klv(this->file->Peek(pos, KEY_SIZE + 1 + sizeof(quint64)));
        const QByteArray key = klv.ReadBytes(KEY_SIZE);
        if(!key.startsWith("\x06\x0E\x2B\x34"))
        {
            ThrowDamaged();
        }
        const quint8 length = klv.ReadU8();
        quint64 size = length;
        if(length & 0x80)
        {
            const quint8 count = length & 0x7F;
            if(!count || count > sizeof(quint64))
            {
                ThrowDamaged();
            }
            size = 0;
            for(quint8 index = 0; index < count; index++)
            {
                size = (size << 8) | klv.ReadU8();
            }
        }
        pos += klv.GetPos();
        if(size > this->file->GetSize() - pos)
        {
            ThrowDamaged();
        }
        if(key.mid(8, 4) == essence)
        {
            const QString type = key[12] == 0x15 ? QStringLiteral("video") : key[12] == 0x16 ? QStringLiteral("audio") : QStringLiteral("data");
            Add(QStringLiteral("%1-%2").arg(type, QString::fromLatin1(key.right(4).toHex())), pos, size);
        }
        pos += size;
    }
}

}
