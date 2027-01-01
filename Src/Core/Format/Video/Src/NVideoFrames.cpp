#include "NVideoFrames.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NPngImage.h"
#include "NVideoParts.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] QByteArray Decode(const NVideoFrames& video, QByteArray data)
{
    const quint32 row = video.width * NVideoFrames::CHANNELS;
    constexpr quint32 ALIGNMENT = 4;
    const quint32 stride = video.isPacked ? row : (row + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    const quint32 size = stride * video.height;
    if(video.isPacked)
    {
        constexpr qsizetype TRAILER = sizeof(quint32);
        constexpr quint16 HEADER_DIVISOR = 31;
        constexpr quint8 DICTIONARY = 0x20;
        if(data.size() < 2 + TRAILER || (data[1] & DICTIONARY) || (!IS_FUZZING && qFromBigEndian<quint16>(data.constData()) % HEADER_DIVISOR != 0))
        {
            ThrowDamaged();
        }
        const quint32 expected = qFromBigEndian<quint32>(data.constData() + data.size() - TRAILER);
        data.chop(TRAILER);
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(std::move(data)));
        data = NGamePack::ReadAll(*source, size);
        const std::span bytes(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
        if(!IS_FUZZING && NZlibEncoder::UpdateAdler(1, bytes) != expected)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    if(data.size() != size)
    {
        ThrowDamaged();
    }
    std::vector<quint8> pixels(size_t{ video.width } * video.height * NPngImage::PIXEL_SIZE);
    size_t dest = 0;
    for(quint32 y = 0; y < video.height; y++)
    {
        const auto* line = reinterpret_cast<const quint8*>(data.constData()) + (video.isTopDown ? y : video.height - 1 - y) * stride;
        for(quint32 x = 0; x < row; x += NVideoFrames::CHANNELS)
        {
            pixels[dest++] = line[x + 2];
            pixels[dest++] = line[x + 1];
            pixels[dest++] = line[x];
            pixels[dest++] = 0xFF;
        }
    }
    const QByteArray png = NPngImage::Make(video.width, video.height, pixels);
    return png;
}

}

void NVideoFrames::AddFrame(NPackedReader& reader, const NFileReaderPtr& file, const NExtent part, const quint32 index) const
{
    if(!part.size || part.size > MAX_FRAME_BYTES || index > MAX_FRAMES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QString base = QStringLiteral("frame%1").arg(index, 7, 10, QLatin1Char('0'));
    if(this->isJpeg)
    {
        NGamePack::AddStored(reader, file, base + QStringLiteral(".jpg"), part);
        return;
    }
    NArchiveEntry entry;
    entry.path = base + QStringLiteral(".png");
    entry.size = NArchiveEntry::UNKNOWN_SIZE;
    constexpr quint64 WORK_BYTES_PER_PIXEL = 32;
    const quint64 memory = part.size + WORK_BYTES_PER_PIXEL * this->width * this->height;
    reader.AddFile(std::move(entry), std::nullopt, std::nullopt, [file, part, info = *this]
                   {
                       auto source = std::make_unique<NMemorySource>(Decode(info, file->ReadBlock(part.offset, part.size)));
                       return source;
                   },
                   memory);
}

QList<NPackSlot> NVideoFrames::GetSlots()
{
    return { { FRAMES, NSlotKind::FILES, { QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg") }, false, {}, {} },
             { RATE, NSlotKind::ONE_FILE, { NVideoFrames::TIMING }, false, {}, {} },
             NVideoParts::GetSlot(false) };
}

void NVideoFrames::ReadTiming(const NPackJob& job, const NPackInput& input)
{
    constexpr quint64 MAX_TEXT = 64;
    const QList<NPackItem> files = job.GetFiles(RATE);
    if(files.isEmpty())
    {
        return;
    }
    const QList<QByteArray> parts = input.Read(files.front(), MAX_TEXT).trimmed().split('/');
    if(files.size() != 1 || parts.size() > 2)
    {
        ThrowDamaged();
    }
    this->rate = parts.front().toUInt();
    this->scale = parts.size() == 2 ? parts.back().toUInt() : 1;
}

// Baseline JPEG. The compressed scan is copied without re-encoding.
void NVideoFrames::ReadJpeg(const QByteArray& frame)
{
    constexpr quint8 START_FRAME = 0xC0;
    constexpr quint8 START_SCAN = 0xDA;
    constexpr quint8 PRECISION = 8;
    NByteParser parser(frame);
    parser.Skip(2);
    bool hasFrame = false;
    while(parser.GetLeft() && parser.ReadU8() == 0xFF)
    {
        quint8 marker = parser.ReadU8();
        while(marker == 0xFF)
        {
            marker = parser.ReadU8();
        }
        const quint16 size = parser.ReadBe16();
        if(size < 2 || size - 2U > parser.GetLeft())
        {
            ThrowDamaged();
        }
        if(marker == START_FRAME)
        {
            NByteParser header(parser.ReadBytes(size - 2));
            if(hasFrame || header.ReadU8() != PRECISION)
            {
                ThrowUnsupported(QStringLiteral("JPEG"));
            }
            this->height = header.ReadBe16();
            this->width = header.ReadBe16();
            const quint8 channels = header.ReadU8();
            if(channels != NVideoFrames::CHANNELS || header.GetLeft() != channels * 3U)
            {
                ThrowUnsupported(QStringLiteral("JPEG"));
            }
            hasFrame = true;
        }
        else if(marker == START_SCAN)
        {
            if(hasFrame && size > 2 && parser.GetLeft() > size && frame.endsWith("\xFF\xD9"))
            {
                return;
            }
            break;
        }
        else
        {
            parser.Skip(size - 2);
        }
    }
    ThrowUnsupported(QStringLiteral("JPEG"));
}

std::vector<quint8> NVideoFrames::PackPng(const QByteArray& frame, const NPackLevel level)
{
    constexpr qsizetype DEPTH_OFFSET = 24;
    constexpr quint8 CHANNEL_BITS = 8;
    if(frame.size() > DEPTH_OFFSET && static_cast<quint8>(frame[DEPTH_OFFSET]) > CHANNEL_BITS)
    {
        ThrowUnsupported(QStringLiteral("PNG bit depth"));
    }
    const std::optional<NPixels> pixels = NPngImage::Read(frame, NVideoFrames::MAX_PIXELS);
    if(!pixels)
    {
        ThrowUnsupported(QStringLiteral("PNG"));
    }
    this->width = pixels->width;
    this->height = pixels->height;
    this->Check();
    std::vector<quint8> bgr(size_t{ this->width } * this->height * NVideoFrames::CHANNELS);
    size_t dest = 0;
    for(quint32 y = this->height; y > 0; y--)
    {
        size_t pos = size_t{ y - 1 } * this->width * NPngImage::PIXEL_SIZE;
        for(quint32 x = 0; x < this->width; x++, pos += NPngImage::PIXEL_SIZE)
        {
            if(pixels->data[pos + 3] != 0xFF)
            {
                ThrowUnsupported(QStringLiteral("PNG alpha"));
            }
            bgr[dest++] = pixels->data[pos + 2];
            bgr[dest++] = pixels->data[pos + 1];
            bgr[dest++] = pixels->data[pos];
        }
    }
    std::vector<quint8> packed = NZlibEncoder::Pack(bgr, level);
    return packed;
}

}
