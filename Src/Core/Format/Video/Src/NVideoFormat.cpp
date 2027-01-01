#include "NVideoFormat.h"

#include "NVideoParts.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] bool IsOggVideo(const NFileReader& file)
{
    constexpr quint64 PAGE_HEADER = 27;
    constexpr quint64 MAX_STREAMS = 128;
    quint64 pos = 0;
    for(quint64 index = 0; index < MAX_STREAMS; index++)
    {
        const QByteArray page = file.Peek(pos, PAGE_HEADER);
        if(page.size() != PAGE_HEADER || !page.startsWith("OggS") || !(page[5] & 2))
        {
            break;
        }
        const quint8 count = static_cast<quint8>(page[26]);
        const QByteArray lengths = file.Peek(pos + PAGE_HEADER, count);
        pos += PAGE_HEADER + count;
        const QByteArray magic = file.Peek(pos, 16);
        if(magic.startsWith("\x80theora") || magic.startsWith("\x01video") || magic.startsWith("OVP80")
           || magic.startsWith("BBCD") || magic.startsWith("KW-DIRAC"))
        {
            return true;
        }
        for(const quint8 length : lengths)
        {
            pos += length;
        }
    }
    return false;
}

}

NVideoKind NVideoParts::Identify(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, 64);
    const QByteArray box = head.mid(4, 4);
    if(box == "ftyp" || box == "moov" || box == "mdat" || box == "wide" || box == "free")
    {
        return NVideoKind::MP4;
    }
    if(head.startsWith("\x1A\x45\xDF\xA3"))
    {
        return NVideoKind::MATROSKA;
    }
    if(head.startsWith("FLV\x01") && head.size() >= 9 && (head[4] & 1))
    {
        return NVideoKind::FLASH;
    }
    if(head.startsWith("DKIF"))
    {
        return NVideoKind::IVF;
    }
    if(head.startsWith(QByteArrayLiteral("\0\0\x01\xBA")))
    {
        return NVideoKind::PROGRAM;
    }
    if(head.startsWith(QByteArrayLiteral("\x12\0\x0A")))
    {
        return NVideoKind::AV1;
    }
    if(head.startsWith(QByteArrayLiteral("\0\0\x01")) || head.startsWith(QByteArrayLiteral("\0\0\0\x01")))
    {
        // Require a sequence header. A start code alone is shared with many non-video files.
        constexpr size_t PROBE_SIZE = 64 * 1024;
        const QByteArray sample = file.Peek(0, PROBE_SIZE);
        const QByteArray marker = QByteArrayLiteral("\0\0\x01");
        qsizetype pos = 0;
        while((pos = sample.indexOf(marker, pos)) >= 0)
        {
            pos += marker.size();
            if(pos + 2 > sample.size())
            {
                break;
            }
            const quint8 first = sample[pos];
            const quint8 second = sample[pos + 1];
            if(first == 0xB0 || first == 0xB6)
            {
                return NVideoKind::MPEG4;
            }
            if(first == 0xB3 && (sample.contains(QByteArrayLiteral("\0\0\x01\xB5")) || sample.contains(QByteArrayLiteral("\0\0\x01\0"))))
            {
                return NVideoKind::MPEG;
            }
            if((first & 0x9F) == 7 && (first & 0x60))
            {
                return NVideoKind::AVC;
            }
            if((first == 0x40 || first == 0x42) && (second & 7))
            {
                return NVideoKind::HEVC;
            }
            if(first == 0 && (second >> 3) == 15 && (second & 7))
            {
                return NVideoKind::VVC;
            }
        }
    }
    if(head.startsWith(QByteArray::fromHex("060e2b34020501010d01020101")))
    {
        return NVideoKind::MXF;
    }
    if(head.startsWith(QByteArray::fromHex("3026b2758e66cf11a6d900aa0062ce6c")))
    {
        return NVideoKind::ASF;
    }
    if(head.startsWith("OggS") && IsOggVideo(file))
    {
        return NVideoKind::OGG;
    }
    if(head.size() >= 5 && (head[0] == 'G' || head[4] == 'G'))
    {
        constexpr size_t PROBE = 3 * 204;
        const QByteArray packets = file.Peek(0, PROBE);
        for(const int stride : { 188, 192, 204 })
        {
            const int start = stride == 192 ? 4 : 0;
            if(packets.size() >= stride * 3 && packets[start] == 'G' && packets[start + stride] == 'G' && packets[start + 2 * stride] == 'G')
            {
                return NVideoKind::TRANSPORT;
            }
        }
    }
    return NVideoKind::UNKNOWN;
}

QStringList NVideoFormat::GetSuffixes() const
{
    const QStringList suffixes = NVideoParts::GetSuffixes();
    return suffixes;
}

bool NVideoFormat::IsMatch(const NFileReader& file) const
{
    const NVideoKind kind = NVideoParts::Identify(file);
    return kind != NVideoKind::UNKNOWN;
}

NArchiveReaderPtr NVideoFormat::Open(const NFileReaderPtr& file) const
{
    const NVideoKind kind = NVideoParts::Identify(*file);
    NVideoParts parts(file);
    switch(kind)
    {
    case NVideoKind::MP4:
    case NVideoKind::MATROSKA:
    {
        NArchiveReaderPtr images = kind == NVideoKind::MP4 ? parts.ReadMp4() : parts.ReadMatroska();
        if(images)
        {
            return images;
        }
        break;
    }
    case NVideoKind::TRANSPORT:
        parts.ReadTransport();
        break;
    case NVideoKind::PROGRAM:
        parts.ReadProgram();
        break;
    case NVideoKind::FLASH:
        parts.ReadFlash();
        break;
    case NVideoKind::OGG:
        parts.ReadOgg();
        break;
    case NVideoKind::ASF:
        parts.ReadAsf();
        break;
    case NVideoKind::MXF:
        parts.ReadMxf();
        break;
    case NVideoKind::IVF:
        parts.ReadIvf();
        break;
    case NVideoKind::AVC:
    case NVideoKind::HEVC:
    case NVideoKind::VVC:
    case NVideoKind::MPEG:
    case NVideoKind::MPEG4:
        parts.ReadElementary(kind);
        break;
    case NVideoKind::AV1:
        parts.ReadObu();
        break;
    default:
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = parts.Finish(kind);
    return reader;
}

}
