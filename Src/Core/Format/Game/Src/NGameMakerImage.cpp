#include "NGameMakerImage.h"

#include <QtEndian>

#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
constexpr size_t CHANNELS = 4;

}

bool NGameMakerImage::IsPng(const QByteArray& head)
{
    const bool isPng = head.startsWith("\x89PNG");
    return isPng;
}

QByteArray NGameMakerImage::ToPng(const NFileReaderPtr& file, const NExtent& data)
{
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint32 MAX_SIDE = 32768;
    constexpr quint64 MAX_PIXELS_PER_BYTE = 64 * 1024; // a run is at most 8 KiB long, and bzip2 makes that much smaller
    QByteArray head = file->ReadBlock(data.offset, std::min(data.size, HEADER_SIZE));
    NExtent packed = data;
    if(head.startsWith("2zoq"))
    {
        // The size of the unpacked picture follows in newer versions.
        const QByteArray start = file->Peek(data.offset + 8, 8);
        const quint64 headerSize = start.startsWith("BZh") ? 8 : HEADER_SIZE;
        NBzip2Decoder source(MakeInput(std::make_unique<NFileSource>(file, packed.offset + headerSize, packed.size - headerSize)));
        head = NGamePack::ReadAll(source, MAX_SIZE);
    }
    else if(head.startsWith("fioq") && head.size() == HEADER_SIZE)
    {
        const quint64 size = qFromLittleEndian<quint32>(head.constData() + 8);
        head = file->ReadBlock(packed.offset, std::min(packed.size, HEADER_SIZE + size));
    }
    NByteParser bytes(head);
    if(bytes.ReadBytes(4) != "fioq")
    {
        ThrowUnsupported(QStringLiteral("GameMaker"));
    }
    const quint32 width = bytes.ReadLe16();
    const quint32 height = bytes.ReadLe16();
    bytes.Skip(sizeof(quint32));
    if(width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE || quint64{ width } * height / MAX_PIXELS_PER_BYTE > static_cast<quint64>(head.size()))
    {
        ThrowDamaged();
    }
    const std::vector<quint8> pixels = Unpack(bytes, size_t{ width } * height);
    QByteArray png = NPngImage::Make(width, height, pixels);
    return png;
}

std::vector<quint8> NGameMakerImage::Unpack(NByteParser& packed, size_t pixelCount)
{
    constexpr quint8 IS_NEAR = 0x80;  // 10rrggbb
    constexpr quint8 IS_RUN = 0x40;   // 010nnnnn
    constexpr quint8 IS_LONG = 0x20;  // 011nnnnn nnnnnnnn
    constexpr quint8 IS_FAR = 0x40;   // 110rrrrr ggggbbbb
    constexpr quint8 IS_ALPHA = 0x20; // 1110rrrr rgggggbb bbbaaaaa
    constexpr quint8 IS_NEW = 0x10;   // 1111rgba, and a byte for each that changed
    constexpr unsigned SHORT_RUNS = 32;
    using NPixel = std::array<quint8, CHANNELS>;
    std::array<NPixel, 64> known{};
    NPixel pixel = { 0, 0, 0, 255 };
    std::vector<quint8> out;
    out.reserve(pixelCount * CHANNELS);
    const auto change = [&pixel](size_t channel, int difference)
    {
        pixel[channel] = static_cast<quint8>(pixel[channel] + difference);
    };
    while(out.size() < pixelCount * CHANNELS)
    {
        const quint8 first = packed.ReadU8();
        unsigned count = 1;
        if((first & (IS_NEAR | IS_RUN)) == 0)
        {
            pixel = known[first];
        }
        else if((first & IS_NEAR) == 0)
        {
            count += first & 0x1F;
            if((first & IS_LONG) != 0)
            {
                count = (static_cast<unsigned>(first & 0x1F) << 8 | packed.ReadU8()) + SHORT_RUNS + 1;
            }
        }
        else if((first & IS_FAR) == 0)
        {
            change(0, (first >> 4 & 3) - 1);
            change(1, (first >> 2 & 3) - 1);
            change(2, (first & 3) - 1);
        }
        else if((first & IS_ALPHA) == 0)
        {
            const quint8 second = packed.ReadU8();
            change(0, (first & 0x1F) - 15);
            change(1, (second >> 4) - 7);
            change(2, (second & 0xF) - 7);
        }
        else if((first & IS_NEW) == 0)
        {
            const quint8 second = packed.ReadU8();
            const quint8 third = packed.ReadU8();
            change(0, ((first & 0xF) << 1 | second >> 7) - 15);
            change(1, (second >> 2 & 0x1F) - 15);
            change(2, ((second & 3) << 3 | third >> 5) - 15);
            change(3, (third & 0x1F) - 15);
        }
        else
        {
            for(size_t channel = 0; channel < CHANNELS; channel++)
            {
                if((first >> (CHANNELS - 1 - channel) & 1) != 0)
                {
                    pixel[channel] = packed.ReadU8();
                }
            }
        }
        known[(pixel[0] ^ pixel[1] ^ pixel[2] ^ pixel[3]) % known.size()] = pixel;
        for(; count > 0 && out.size() < pixelCount * CHANNELS; count--)
        {
            out.insert(out.end(), pixel.begin(), pixel.end());
        }
    }
    return out;
}

}
