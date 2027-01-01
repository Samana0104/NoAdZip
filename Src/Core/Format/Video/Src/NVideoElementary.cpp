#include "NVideoParts.h"

#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

enum class NUnitKind
{
    PICTURE,
    CONFIG,
    EXTRA
};

[[nodiscard]] NUnitKind Classify(const NVideoKind kind, const quint8 first, const quint8 second)
{
    quint8 type = first;
    NUnitKind unit = NUnitKind::EXTRA;
    switch(kind)
    {
    case NVideoKind::AVC:
        type &= 0x1F;
        if(type >= 1 && type <= 5)
        {
            unit = NUnitKind::PICTURE;
        }
        else if(type == 7 || type == 8)
        {
            unit = NUnitKind::CONFIG;
        }
        break;
    case NVideoKind::HEVC:
        type = (first >> 1) & 0x3F;
        if(type < 32)
        {
            unit = NUnitKind::PICTURE;
        }
        else if(type <= 34)
        {
            unit = NUnitKind::CONFIG;
        }
        break;
    case NVideoKind::VVC:
        type = second >> 3;
        if(type < 12)
        {
            unit = NUnitKind::PICTURE;
        }
        else if(type >= 14 && type <= 18)
        {
            unit = NUnitKind::CONFIG;
        }
        break;
    case NVideoKind::MPEG:
        if(type <= 0xAF)
        {
            unit = NUnitKind::PICTURE;
        }
        else if(type == 0xB3 || type == 0xB5)
        {
            unit = NUnitKind::CONFIG;
        }
        break;
    case NVideoKind::MPEG4:
        unit = type == 0xB6 ? NUnitKind::PICTURE : NUnitKind::CONFIG;
        break;
    default:
        ThrowDamaged();
    }
    return unit;
}

}

void NVideoParts::ReadElementary(const NVideoKind kind)
{
    constexpr quint64 BATCH = 1024 * 1024;
    constexpr quint64 OVERLAP = 5; // up to four start bytes and two header bytes
    const QByteArray marker = QByteArrayLiteral("\0\0\x01");
    quint64 previous = 0;
    NUnitKind unit = NUnitKind::EXTRA;
    bool hasPicture = false;
    const auto finish = [&](const quint64 end)
    {
        if(end > previous && unit != NUnitKind::EXTRA)
        {
            Add(unit == NUnitKind::PICTURE ? QStringLiteral("pictures") : QStringLiteral("parameters"), previous, end - previous);
            hasPicture = hasPicture || unit == NUnitKind::PICTURE;
        }
    };
    const quint64 size = this->file->GetSize();
    for(quint64 base = 0; base < size; base += BATCH)
    {
        const quint64 start = base ? base - 1 : 0;
        const QByteArray bytes = this->file->ReadBlock(start, std::min(size - start, BATCH + OVERLAP));
        qsizetype pos = static_cast<qsizetype>(base - start);
        while((pos = bytes.indexOf(marker, pos)) >= 0 && start + pos < base + BATCH)
        {
            const qsizetype header = pos + marker.size();
            if(header >= bytes.size() || (header + 1 >= bytes.size() && (kind == NVideoKind::VVC || kind == NVideoKind::HEVC)))
            {
                ThrowDamaged();
            }
            const quint64 offset = start + pos - (pos && !bytes[pos - 1] ? 1 : 0);
            finish(offset);
            previous = offset;
            unit = Classify(kind, bytes[header], header + 1 < bytes.size() ? bytes[header + 1] : 0);
            pos = header;
        }
    }
    finish(size);
    if(!hasPicture)
    {
        ThrowDamaged();
    }
}

void NVideoParts::ReadObu()
{
    constexpr quint8 HAS_EXTENSION = 4;
    constexpr quint8 HAS_SIZE = 2;
    constexpr quint8 FORBIDDEN_AND_RESERVED = 0x81;
    constexpr int MAX_LENGTH_BYTES = 8;
    quint64 pos = 0;
    bool hasPicture = false;
    while(pos < this->file->GetSize())
    {
        NByteParser parser(this->file->Peek(pos, 2 + MAX_LENGTH_BYTES));
        const quint8 flags = parser.ReadU8();
        if((flags & FORBIDDEN_AND_RESERVED) || !(flags & HAS_SIZE))
        {
            ThrowDamaged();
        }
        const quint8 type = (flags >> 3) & 0x0F;
        parser.Skip(flags & HAS_EXTENSION ? 1 : 0);
        quint64 size = 0;
        for(int index = 0; index < MAX_LENGTH_BYTES; index++)
        {
            const quint8 byte = parser.ReadU8();
            size |= static_cast<quint64>(byte & 0x7F) << (7 * index);
            if(!(byte & 0x80))
            {
                break;
            }
            if(index == MAX_LENGTH_BYTES - 1)
            {
                ThrowDamaged();
            }
        }
        const bool isPicture = type == 3 || type == 4 || type == 6 || type == 7;
        hasPicture = hasPicture || isPicture;
        size += parser.GetPos();
        Add(isPicture ? QStringLiteral("pictures") : QStringLiteral("parameters"), pos, size);
        pos += size;
    }
    if(!hasPicture)
    {
        ThrowDamaged();
    }
}

}
