#include "NAviWriter.h"

#include "NVideoFrames.h"
#include "NByteBuilder.h"
#include "NPackField.h"
#include "NVideoParts.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 INDEX_SIZE = 16;

[[nodiscard]] NByteBuilder Header(const NVideoFrames& video, const bool isJpeg, const quint32 count, const quint32 largest, const quint32 mediaSize)
{
    constexpr quint32 HAS_INDEX = 0x10;
    constexpr quint32 MAIN_SIZE = 56;
    constexpr quint32 STREAM_SIZE = 56;
    constexpr quint32 BITMAP_SIZE = 40;
    constexpr quint32 CHUNK_HEAD = 8;
    constexpr quint32 LIST_TYPE = 4;
    constexpr quint32 DEFAULT_QUALITY = 0xFFFFFFFF;
    const QByteArray codec = isJpeg ? QByteArrayLiteral("MJPG") : QByteArrayLiteral("ZLIB");
    const QByteArray config = isJpeg ? QByteArray() : QByteArrayLiteral("\x04\0\0\0\x02\xFF\0\x03");
    const quint32 formatSize = BITMAP_SIZE + config.size();
    const quint32 streamList = LIST_TYPE + CHUNK_HEAD * 2 + STREAM_SIZE + formatSize;
    const quint32 headerList = LIST_TYPE + CHUNK_HEAD * 2 + MAIN_SIZE + streamList;
    const quint64 total = LIST_TYPE + CHUNK_HEAD * 3 + headerList + quint64{ mediaSize } + INDEX_SIZE * count;

    NByteBuilder head;
    head.AddBytes("RIFF");
    head.AddLe(NPackField::Fit<quint32>(total));
    head.AddBytes("AVI LIST");
    head.AddLe(headerList);
    head.AddBytes("hdrlavih");
    head.AddLe(MAIN_SIZE);
    head.AddLe<quint32>(NVideoFrames::SECOND_US * video.scale / video.rate);
    head.AddLe<quint32>(0); // max bytes per second, unknown
    head.AddLe<quint32>(0);
    head.AddLe(HAS_INDEX);
    head.AddLe(count);
    head.AddLe<quint32>(0);
    head.AddLe<quint32>(1); // streams
    head.AddLe(largest);
    head.AddLe(video.width);
    head.AddLe(video.height);
    head.AddBytes(QByteArray(16, 0));

    head.AddBytes("LIST");
    head.AddLe(streamList);
    head.AddBytes("strlstrh");
    head.AddLe(STREAM_SIZE);
    head.AddBytes("vids");
    head.AddBytes(codec);
    head.AddBytes(QByteArray(12, 0)); // flags, priority, language, initial frames
    head.AddLe(video.scale);
    head.AddLe(video.rate);
    head.AddLe<quint32>(0);
    head.AddLe(count);
    head.AddLe(largest);
    head.AddLe(DEFAULT_QUALITY);
    head.AddLe<quint32>(0); // variable size
    head.AddLe<quint32>(0); // origin
    head.AddLe<quint16>(video.width);
    head.AddLe<quint16>(video.height);

    head.AddBytes("strf");
    head.AddLe(formatSize);
    head.AddLe(formatSize);
    head.AddLe(video.width);
    head.AddLe(video.height);
    head.AddLe<quint16>(1);
    head.AddLe(NVideoFrames::DEPTH);
    head.AddBytes(codec);
    head.AddLe(video.width * video.height * NVideoFrames::CHANNELS);
    head.AddBytes(QByteArray(16, 0)); // resolution and palette
    head.AddBytes(config);
    head.AddBytes("LIST");
    head.AddLe(mediaSize);
    head.AddBytes("movi");
    return head;
}

}

QStringList NAviWriter::GetSuffixes() const
{
    return { QStringLiteral("avi") };
}

QList<NPackSlot> NAviWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NVideoFrames::GetSlots();
    return places;
}

void NAviWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 KEY_FRAME = 0x10;
    const QList<NPackItem> frames = job.GetFiles(NVideoFrames::FRAMES);
    if(NVideoParts::HasParts(job))
    {
        if(!frames.isEmpty() || job.FindFile(NVideoFrames::RATE))
        {
            ThrowUnsupported(job.suffix);
        }
        NVideoParts::Restore(job, input, out);
        return;
    }
    if(frames.isEmpty())
    {
        ThrowDamaged();
    }
    if(frames.size() > NVideoFrames::MAX_FRAMES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 count = static_cast<quint32>(frames.size());
    NVideoFrames video;
    video.ReadTiming(job, input);
    bool isJpeg = false;
    quint64 origin = 0;
    quint32 largest = 0;
    NByteBuilder index;
    index.AddBytes("idx1");
    index.AddLe(count * INDEX_SIZE);
    for(const NPackItem& item : frames)
    {
        const QByteArray data = input.Read(item, NVideoFrames::MAX_FRAME_BYTES);
        const bool isPhoto = data.startsWith("\xFF\xD8");
        NVideoFrames current = video;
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
        if(!origin)
        {
            video = current;
            isJpeg = isPhoto;
            out.Write(Header(video, isJpeg, count, 0, 0).GetBytes());
            origin = out.GetPos() - 4; // offsets start at the movi tag
        }
        if(current.width != video.width || current.height != video.height || isPhoto != isJpeg)
        {
            ThrowUnsupported(item.path);
        }
        const quint32 size = NPackField::Fit<quint32>(isJpeg ? data.size() : packed.size());
        largest = std::max(largest, size);
        index.AddBytes("00dc");
        index.AddLe(KEY_FRAME);
        index.AddLe(NPackField::Fit<quint32>(out.GetPos() - origin));
        index.AddLe(size);
        NByteBuilder chunk;
        chunk.AddBytes("00dc");
        chunk.AddLe(size);
        out.Write(chunk.GetBytes());
        if(isJpeg)
        {
            out.Write(data);
        }
        else
        {
            out.Write(packed);
        }
        if(size & 1)
        {
            out.Write(QByteArray(1, 0));
        }
    }
    const quint32 mediaSize = NPackField::Fit<quint32>(out.GetPos() - origin);
    out.Write(index.GetBytes());
    out.WriteAt(0, Header(video, isJpeg, count, largest, mediaSize).GetBytes());
}

}
