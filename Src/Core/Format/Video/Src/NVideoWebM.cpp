#include "NVideoFrames.h"

#include "NByteBuilder.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECOND_NS = 1'000'000'000;
constexpr quint64 TICK_NS = 1'000'000;
constexpr quint64 SIZE_MARKER = quint64{ 1 } << 56;
constexpr quint8 TRACK_ONE = 0x81;
constexpr quint8 KEY_FRAME = 0x80;
constexpr quint64 IVF_HEADER = 32;
constexpr quint64 FRAME_HEADER = 12;

[[nodiscard]] QByteArray Integer(const quint64 value)
{
    QByteArray data(sizeof(value), Qt::Uninitialized);
    qToBigEndian(value, data.data());
    qsizetype start = 0;
    while(start < data.size() - 1 && !data[start])
    {
        start++;
    }
    const QByteArray bytes = data.mid(start);
    return bytes;
}

[[nodiscard]] QByteArray Head(const quint32 tag, const quint64 size)
{
    if(size >= SIZE_MARKER - 1)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    quint64 marker = 0x80;
    while(size >= marker - 1)
    {
        marker <<= 7;
    }
    const QByteArray head = Integer(tag) + Integer(marker | size);
    return head;
}

[[nodiscard]] QByteArray Element(const quint32 tag, const QByteArray& bytes)
{
    const QByteArray element = Head(tag, bytes.size()) + bytes;
    return element;
}

[[nodiscard]] QByteArray Number(const quint32 tag, const quint64 value)
{
    const QByteArray bytes = Element(tag, Integer(value));
    return bytes;
}

[[nodiscard]] QByteArray Bitmap(const NVideoFrames& video)
{
    constexpr quint32 BITMAP_SIZE = 48;
    NByteBuilder bitmap;
    bitmap.AddLe(BITMAP_SIZE);
    bitmap.AddLe(video.width);
    bitmap.AddLe(video.height);
    bitmap.AddLe<quint16>(1);
    bitmap.AddLe(NVideoFrames::DEPTH);
    bitmap.AddBytes("ZLIB");
    bitmap.AddLe(video.width * video.height * NVideoFrames::CHANNELS);
    bitmap.AddBytes(QByteArray(16, 0));
    bitmap.AddBytes(QByteArrayLiteral("\x04\0\0\0\x02\xFF\0\x03"));
    const auto& data = bitmap.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

[[nodiscard]] quint64 BeginMovie(NFileWriter& out, const NVideoFrames& video, const QByteArray& codec, const bool isWeb)
{
    const QByteArray ebml = Number(0x4286, 1) + Number(0x42F7, 1) + Number(0x42F2, 4) + Number(0x42F3, 8) + Element(0x4282, isWeb ? "webm" : "matroska") + Number(0x4287, 4) + Number(0x4285, 2);
    out.Write(Element(0x1A45DFA3, ebml));
    out.Write(Integer(0x18538067));
    const quint64 position = out.GetPos();
    out.Write(Integer(SIZE_MARKER));
    const QByteArray info = Number(0x2AD7B1, TICK_NS) + Element(0x4D80, "NoAdZip") + Element(0x5741, "NoAdZip");
    out.Write(Element(0x1549A966, info));
    const QByteArray dimensions = Number(0xB0, video.width) + Number(0xBA, video.height);
    QByteArray track = Number(0xD7, 1) + Number(0x73C5, 1) + Number(0x83, 1) + Number(0x9C, 0) + Number(0x23E383, SECOND_NS * video.scale / video.rate) + Element(0x86, codec) + Element(0xE0, dimensions);
    if(codec == "V_MS/VFW/FOURCC")
    {
        track += Element(0x63A2, Bitmap(video));
    }
    out.Write(Element(0x1654AE6B, Element(0xAE, track)));
    return position;
}

void WriteBlock(NFileWriter& out, const NVideoFrames& video, const quint64 stamp, const bool isKey, const std::span<const quint8> payload)
{
    constexpr quint64 TICKS = SECOND_NS / TICK_NS;
    constexpr quint64 BLOCK_HEADER = 4;
    if(stamp > (std::numeric_limits<quint64>::max() - video.rate / 2) / (TICKS * video.scale))
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint64 time = (stamp * TICKS * video.scale + video.rate / 2) / video.rate;
    const QByteArray prefix = Number(0xE7, time) + Head(0xA3, BLOCK_HEADER + payload.size());
    out.Write(Head(0x1F43B675, prefix.size() + BLOCK_HEADER + payload.size()) + prefix);
    const std::array<quint8, BLOCK_HEADER> header{ TRACK_ONE, 0, 0, static_cast<quint8>(isKey ? KEY_FRAME : 0) };
    out.Write(header);
    out.Write(payload);
}

[[nodiscard]] quint64 WriteIvf(const NPackItem& item, const NPackInput& input, NFileWriter& out, const bool isWeb)
{
    const NSourcePtr source = input.Open(item);
    quint64 left = item.size;
    const auto read = [&](const quint64 size)
    {
        if(size > left || size > NVideoFrames::MAX_FRAME_BYTES)
        {
            ThrowDamaged();
        }
        QByteArray bytes(static_cast<qsizetype>(size), Qt::Uninitialized);
        source->ReadExact(reinterpret_cast<quint8*>(bytes.data()), size);
        left -= size;
        input.GetMonitor().Advance(size);
        return bytes;
    };
    NByteParser head(read(IVF_HEADER));
    if(head.ReadBytes(4) != "DKIF" || head.ReadLe16() != 0 || head.ReadLe16() != IVF_HEADER)
    {
        ThrowDamaged();
    }
    const QByteArray codec = head.ReadBytes(4);
    if(codec != "VP80" && codec != "VP90")
    {
        ThrowUnsupported(QStringLiteral("IVF codec"));
    }
    NVideoFrames video;
    video.width = head.ReadLe16();
    video.height = head.ReadLe16();
    video.rate = head.ReadLe32();
    video.scale = head.ReadLe32();
    video.Check();
    const quint64 position = BeginMovie(out, video, codec == "VP80" ? "V_VP8" : "V_VP9", isWeb);
    quint64 lastStamp = 0;
    quint32 count = 0;
    while(left)
    {
        NByteParser info(read(FRAME_HEADER));
        const quint32 size = info.ReadLe32();
        const quint64 stamp = info.ReadLe64();
        if(!size || stamp < lastStamp || ++count > NVideoFrames::MAX_FRAMES)
        {
            ThrowDamaged();
        }
        const QByteArray frame = read(size);
        const auto* bytes = reinterpret_cast<const quint8*>(frame.constData());
        // VP9 profiles 0 to 2 have show_existing_frame and frame_type at bits 3 and 2.
        const bool isKey = codec == "VP80" ? !(bytes[0] & 1) : (bytes[0] & 0x30) == 0x30 ? count == 1
                                                                                         : !(bytes[0] & 0x0C);
        WriteBlock(out, video, stamp, isKey, { bytes, size });
        lastStamp = stamp;
    }
    if(!count)
    {
        ThrowDamaged();
    }
    return position;
}

}

void NVideoFrames::WriteMatroska(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    const QList<NPackItem> clips = job.GetFiles(IVF);
    const QList<NPackItem> frames = job.GetFiles(FRAMES);
    const bool isWeb = job.suffix == QStringLiteral("webm");
    quint64 position = 0;
    if(!clips.isEmpty())
    {
        if(clips.size() != 1 || !frames.isEmpty() || job.FindFile(RATE))
        {
            ThrowUnsupported(job.suffix);
        }
        position = WriteIvf(clips.front(), input, out, isWeb);
    }
    else
    {
        if(isWeb || frames.isEmpty() || frames.size() > MAX_FRAMES)
        {
            ThrowUnsupported(job.suffix);
        }
        NVideoFrames video;
        video.ReadTiming(job, input);
        bool isJpeg = false;
        quint64 index = 0;
        for(const NPackItem& item : frames)
        {
            const QByteArray data = input.Read(item, MAX_FRAME_BYTES);
            NVideoFrames current = video;
            const bool isPhoto = data.startsWith("\xFF\xD8");
            std::vector<quint8> packed;
            if(isPhoto)
            {
                current.ReadJpeg(data);
                current.Check();
            }
            else
            {
                packed = current.PackPng(data, job.level);
            }
            if(!index)
            {
                video = current;
                isJpeg = isPhoto;
                position = BeginMovie(out, video, isJpeg ? "V_MJPEG" : "V_MS/VFW/FOURCC", false);
            }
            if(isJpeg != isPhoto || video.width != current.width || video.height != current.height)
            {
                ThrowUnsupported(item.path);
            }
            const std::span image(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
            WriteBlock(out, video, index++, true, isJpeg ? image : std::span<const quint8>(packed));
        }
    }
    const quint64 size = out.GetPos() - position - sizeof(quint64);
    if(size >= SIZE_MARKER - 1)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder length;
    length.AddBe(SIZE_MARKER | size);
    out.WriteAt(position, length.GetBytes());
}

}
