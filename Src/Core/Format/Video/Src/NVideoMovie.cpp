#include "NVideoFrames.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 ONE = 1U << 16;
constexpr quint32 RESOLUTION = 72 * ONE;
constexpr quint32 TRACK_ENABLED = 7;
constexpr quint16 COLOR_TABLE_NONE = 0xFFFF;
constexpr quint16 ALPHA_DEPTH = 32;

[[nodiscard]] QByteArray Word(const quint32 value)
{
    QByteArray bytes(sizeof(value), Qt::Uninitialized);
    qToBigEndian(value, bytes.data());
    return bytes;
}

[[nodiscard]] QByteArray Bytes(const NByteBuilder& builder)
{
    const auto& data = builder.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

[[nodiscard]] QByteArray Box(const QByteArray& type, const QByteArray& data)
{
    constexpr quint32 HEADER = 8;
    const QByteArray box = Word(NPackField::Fit<quint32>(data.size() + HEADER)) + type + data;
    return box;
}

[[nodiscard]] QByteArray Movie(const NVideoFrames& frames, const bool isJpeg, const quint64 offset, const NByteBuilder& sizes)
{
    const quint32 count = static_cast<quint32>(sizes.GetBytes().size() / sizeof(quint32));
    const quint32 duration = NPackField::Fit<quint32>(quint64{ frames.scale } * count);
    const QByteArray matrix = Word(ONE) + QByteArray(12, 0) + Word(ONE) + QByteArray(12, 0) + Word(1U << 30);
    const QByteArray time = QByteArray(12, 0) + Word(frames.rate) + Word(duration);
    const QByteArray mvhd = Box("mvhd", time + Word(ONE) + Word(1U << 24) + QByteArray(8, 0) + matrix + QByteArray(24, 0) + Word(2));
    const QByteArray tkhd = Box("tkhd", Word(TRACK_ENABLED) + QByteArray(8, 0) + Word(1) + Word(0) + Word(duration)
                                         + QByteArray(16, 0) + matrix + Word(frames.width * ONE) + Word(frames.height * ONE));

    // One video track with a single contiguous chunk. Each frame is independently decodable.
    NByteBuilder visual;
    visual.AddBytes(QByteArray(6, 0));
    visual.AddBe<quint16>(1); // local data reference
    visual.AddBytes(QByteArray(4, 0));
    visual.AddBytes("NAZP");
    visual.AddBytes(QByteArray(8, 0));
    visual.AddBe<quint16>(frames.width);
    visual.AddBe<quint16>(frames.height);
    visual.AddBe(RESOLUTION);
    visual.AddBe(RESOLUTION);
    visual.AddBe<quint32>(0);
    visual.AddBe<quint16>(1);
    visual.AddBytes(QByteArray(32, 0)); // compressor name
    visual.AddBe<quint16>(isJpeg ? NVideoFrames::DEPTH : ALPHA_DEPTH);
    visual.AddBe(COLOR_TABLE_NONE);
    const QByteArray sample = Box(isJpeg ? "jpeg" : "png ", Bytes(visual));
    const QByteArray oneEntry = Word(0) + Word(1);
    const QByteArray stsd = Box("stsd", oneEntry + sample);
    const QByteArray stts = Box("stts", oneEntry + Word(count) + Word(frames.scale));
    const QByteArray stsc = Box("stsc", oneEntry + Word(1) + Word(count) + Word(1));
    const QByteArray stsz = Box("stsz", Word(0) + Word(0) + Word(count) + Bytes(sizes));
    const QByteArray stco = Box("stco", oneEntry + Word(NPackField::Fit<quint32>(offset)));
    const QByteArray stbl = Box("stbl", stsd + stts + stsc + stsz + stco);
    const QByteArray dinf = Box("dinf", Box("dref", oneEntry + Box("url ", Word(1))));
    const QByteArray minf = Box("minf", Box("vmhd", Word(1) + QByteArray(8, 0)) + dinf + stbl);
    const QByteArray handler = Box("hdlr", QByteArray(8, 0) + "vide" + QByteArray(12, 0) + QByteArrayLiteral("Video\0"));
    constexpr quint32 UNDEFINED_LANGUAGE = 0x55C40000;
    const QByteArray media = Box("mdia", Box("mdhd", time + Word(UNDEFINED_LANGUAGE)) + handler + minf);
    const QByteArray movie = Box("moov", mvhd + Box("trak", tkhd + media));
    return movie;
}

}

void NVideoFrames::WriteMovie(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    const QList<NPackItem> items = job.GetFiles(FRAMES);
    if(items.isEmpty())
    {
        ThrowDamaged();
    }
    if(items.size() > MAX_FRAMES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const bool isQuickTime = job.suffix == QStringLiteral("mov") || job.suffix == QStringLiteral("qt");
    const QByteArray brand = isQuickTime ? QByteArrayLiteral("qt  ") : QByteArrayLiteral("isom");
    out.Write(Box("ftyp", brand + Word(0) + brand));
    const quint64 start = out.GetPos();
    out.Write(Word(1) + "mdat" + QByteArray(8, 0));
    const quint64 offset = out.GetPos();

    NVideoFrames frames;
    frames.ReadTiming(job, input);
    NByteBuilder sizes;
    bool isJpeg = false;
    for(const NPackItem& item : items)
    {
        const QByteArray image = input.Read(item, MAX_FRAME_BYTES);
        const bool isPhoto = image.startsWith("\xFF\xD8");
        NVideoFrames current = frames;
        if(isPhoto)
        {
            current.ReadJpeg(image);
        }
        else
        {
            const std::optional<NPixels> pixels = NPngImage::Read(image, MAX_PIXELS);
            if(!pixels)
            {
                ThrowUnsupported(item.path);
            }
            current.width = pixels->width;
            current.height = pixels->height;
        }
        current.Check();
        if(!frames.width)
        {
            frames = current;
            isJpeg = isPhoto;
        }
        if(frames.width != current.width || frames.height != current.height || isJpeg != isPhoto)
        {
            ThrowUnsupported(item.path);
        }
        sizes.AddBe<quint32>(static_cast<quint32>(image.size()));
        out.Write(image);
    }
    NByteBuilder length;
    length.AddBe(out.GetPos() - start);
    out.WriteAt(start + 8, length.GetBytes());
    out.Write(Movie(frames, isJpeg, offset, sizes));
}

}
