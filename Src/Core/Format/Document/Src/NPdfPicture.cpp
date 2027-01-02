#include "NPdfPicture.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NPngImage.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr double POINTS_PER_INCH = 72;
constexpr double DEFAULT_DENSITY = 96;
constexpr double MIN_DENSITY = 36; // Files often have senseless numbers.
constexpr double MAX_DENSITY = 2400;
constexpr double CM_PER_INCH = 2.54;
constexpr double METERS_PER_INCH = 0.0254;
constexpr unsigned BYTE_BITS = 8;

// pixels per inch
void SetDensity(NPdfPicture& picture, double x, double y)
{
    const bool isValid = x >= MIN_DENSITY && y >= MIN_DENSITY && x <= MAX_DENSITY && y <= MAX_DENSITY;
    picture.pointsX = POINTS_PER_INCH / (isValid ? x : DEFAULT_DENSITY);
    picture.pointsY = POINTS_PER_INCH / (isValid ? y : DEFAULT_DENSITY);
}

// Cameras write down how they were held.
unsigned ReadAngle(const QByteArray& exif)
{
    constexpr quint64 MARK_SIZE = 6;
    constexpr quint64 TIFF_MARK_SIZE = 4;
    constexpr quint16 ORIENTATION = 0x0112;
    constexpr quint16 UPSIDE_DOWN = 3;
    constexpr quint16 TO_RIGHT = 6;
    constexpr quint16 TO_LEFT = 8;
    const QByteArray tiff = exif.mid(MARK_SIZE);
    const bool isLittle = tiff.startsWith("II");
    NByteParser parser(tiff);
    const auto read16 = [&parser, isLittle]
    {
        const quint16 value = isLittle ? parser.ReadLe16() : parser.ReadBe16();
        return value;
    };
    const auto read32 = [&parser, isLittle]
    {
        const quint32 value = isLittle ? parser.ReadLe32() : parser.ReadBe32();
        return value;
    };
    unsigned angle = 0;
    try
    {
        parser.Skip(TIFF_MARK_SIZE);
        parser.Seek(read32());
        const quint16 count = read16();
        for(quint16 index = 0; index < count; index++)
        {
            const quint16 tag = read16();
            parser.Skip(sizeof(quint16) + sizeof(quint32)); // kind and count
            const quint16 value = read16();
            parser.Skip(sizeof(quint16));
            if(tag == ORIENTATION)
            {
                angle = value == UPSIDE_DOWN ? 180 : (value == TO_RIGHT ? 90 : (value == TO_LEFT ? 270 : 0));
            }
        }
    }
    catch(const NArchiveError&)
    {
        angle = 0; // The picture is still good.
    }
    return angle;
}

std::optional<NPdfPicture> ReadJpeg(const QByteArray& file)
{
    constexpr quint8 MARK = 0xFF;
    constexpr quint8 RESTART = 0xD0;
    constexpr quint8 TEMPORARY = 0x01;
    constexpr quint8 END = 0xD9;
    constexpr quint8 SCAN = 0xDA;
    constexpr quint8 FIRST_FRAME = 0xC0;
    constexpr quint8 LAST_KNOWN_FRAME = 0xC2; // Baseline, extended, and progressive. PDF knows no others.
    constexpr quint8 HUFFMAN_TABLES = 0xC4;
    constexpr quint8 LAST_FRAME = 0xCF;
    constexpr quint8 ARITHMETIC_TABLES = 0xCC;
    constexpr quint8 JFIF = 0xE0;
    constexpr quint8 EXIF = 0xE1;
    constexpr quint8 ADOBE = 0xEE;
    constexpr quint8 GRAY = 1;
    constexpr quint8 RGB = 3;
    constexpr quint8 CMYK = 4;
    constexpr quint64 MARK_SIZE = 2;
    NByteParser parser(file);
    parser.Skip(MARK_SIZE);
    NPdfPicture picture;
    SetDensity(picture, 0, 0);
    quint8 channels = 0;
    bool isAdobe = false;
    bool isScan = false;
    while(!isScan && parser.GetLeft() > MARK_SIZE * 2)
    {
        if(parser.ReadU8() != MARK)
        {
            return std::nullopt;
        }
        quint8 kind = MARK;
        while(kind == MARK && parser.GetLeft() > 0)
        {
            kind = parser.ReadU8();
        }
        isScan = kind == SCAN;
        if(isScan || kind == TEMPORARY || (kind >= RESTART && kind <= END))
        {
            continue;
        }
        const quint16 size = parser.ReadBe16();
        if(size < sizeof(size))
        {
            return std::nullopt;
        }
        const QByteArray part = parser.ReadBytes(size - sizeof(size));
        NByteParser inner(part);
        if(kind >= FIRST_FRAME && kind <= LAST_FRAME && kind != HUFFMAN_TABLES && kind != ARITHMETIC_TABLES)
        {
            const quint8 depth = inner.ReadU8();
            picture.height = inner.ReadBe16();
            picture.width = inner.ReadBe16();
            channels = inner.ReadU8();
            if(depth != BYTE_BITS || kind > LAST_KNOWN_FRAME)
            {
                return std::nullopt;
            }
        }
        else if(kind == JFIF && part.startsWith(QByteArrayView("JFIF\0", 5)) && part.size() >= 12)
        {
            constexpr quint64 UNIT_POS = 7;
            constexpr quint8 PER_CM = 2;
            inner.Skip(UNIT_POS);
            const quint8 unit = inner.ReadU8();
            const double scale = unit == PER_CM ? CM_PER_INCH : (unit == 0 ? 0 : 1);
            const quint16 x = inner.ReadBe16();
            const quint16 y = inner.ReadBe16();
            SetDensity(picture, x * scale, y * scale);
        }
        else if(kind == EXIF && part.startsWith(QByteArrayView("Exif\0\0", 6)))
        {
            picture.angle = ReadAngle(part);
        }
        isAdobe = isAdobe || (kind == ADOBE && part.startsWith("Adobe"));
    }
    if(!isScan || picture.width == 0 || picture.height == 0 || (channels != GRAY && channels != RGB && channels != CMYK))
    {
        return std::nullopt;
    }
    picture.entries = "/Filter /DCTDecode /BitsPerComponent 8 /ColorSpace ";
    picture.entries += channels == GRAY ? "/DeviceGray" : (channels == RGB ? "/DeviceRGB" : "/DeviceCMYK");
    if(channels == CMYK && isAdobe)
    {
        picture.entries += " /Decode [1 0 1 0 1 0 1 0]"; // Adobe stores these inverted.
    }
    picture.data = file;
    return picture;
}

std::optional<NPdfPicture> ReadJpeg2000(const QByteArray& file)
{
    constexpr qsizetype MAX_HEAD = 4096;
    constexpr quint64 NAME_SIZE = 4;
    const qsizetype pos = file.first(std::min(file.size(), MAX_HEAD)).indexOf("ihdr");
    if(pos < 0)
    {
        return std::nullopt;
    }
    NByteParser parser(file);
    parser.Seek(static_cast<quint64>(pos) + NAME_SIZE);
    NPdfPicture picture;
    picture.height = parser.ReadBe32();
    picture.width = parser.ReadBe32();
    SetDensity(picture, 0, 0);
    picture.entries = "/Filter /JPXDecode";
    picture.data = file;
    return picture;
}

QByteArray Pack(const std::vector<quint8>& data)
{
    const std::vector<quint8> packed = NZlibEncoder::Pack(data, NPackLevel::NORMAL);
    return { reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()) };
}

// Separates the colors from the alpha channel.
void SplitAlpha(const QByteArray& file, NPdfPicture& picture)
{
    constexpr size_t COLORS = 3;
    const std::optional<NPixels> pixels = NPngImage::Read(file);
    if(!pixels)
    {
        ThrowDamaged();
    }
    std::vector<quint8> colors;
    std::vector<quint8> alpha;
    colors.reserve(pixels->data.size() / NPngImage::PIXEL_SIZE * COLORS);
    alpha.reserve(pixels->data.size() / NPngImage::PIXEL_SIZE);
    for(size_t pos = 0; pos < pixels->data.size(); pos += NPngImage::PIXEL_SIZE)
    {
        const auto pixel = pixels->data.begin() + static_cast<ptrdiff_t>(pos);
        colors.insert(colors.end(), pixel, pixel + COLORS);
        alpha.push_back(pixels->data[pos + COLORS]);
    }
    picture.entries = "/Filter /FlateDecode /BitsPerComponent 8 /ColorSpace /DeviceRGB";
    picture.data = Pack(colors);
    const bool isSolid = std::ranges::all_of(alpha, [](const quint8 value)
                                             {
                                                 return value == std::numeric_limits<quint8>::max();
                                             });
    if(!isSolid)
    {
        picture.mask = Pack(alpha);
    }
}

std::optional<NPdfPicture> ReadPng(const QByteArray& file)
{
    constexpr quint64 MAGIC_SIZE = 8;
    constexpr quint64 CHUNK_EXTRA = sizeof(quint32) * 3;
    constexpr quint8 GRAY = 0;
    constexpr quint8 COLOR = 2;
    constexpr quint8 PALETTE = 3;
    constexpr quint8 PER_METER = 1;
    constexpr int PALETTE_COLOR_SIZE = 3;
    NByteParser parser(file);
    parser.Skip(MAGIC_SIZE);
    NPdfPicture picture;
    SetDensity(picture, 0, 0);
    quint8 depth = 0;
    quint8 color = 0;
    bool canCopy = true;
    QByteArray palette;
    while(parser.GetLeft() >= CHUNK_EXTRA)
    {
        const quint32 size = parser.ReadBe32();
        const QByteArray name = parser.ReadBytes(sizeof(quint32));
        const QByteArray data = parser.ReadBytes(size);
        parser.Skip(std::min<quint64>(sizeof(quint32), parser.GetLeft()));
        NByteParser inner(data);
        if(name == "IHDR")
        {
            picture.width = inner.ReadBe32();
            picture.height = inner.ReadBe32();
            depth = inner.ReadU8();
            color = inner.ReadU8();
            inner.Skip(sizeof(quint16)); // packing and filter
            canCopy = inner.ReadU8() == 0 && (color == GRAY || color == COLOR || color == PALETTE);
        }
        else if(name == "PLTE")
        {
            palette = data;
        }
        else if(name == "tRNS")
        {
            canCopy = false;
        }
        else if(name == "pHYs" && data.size() > static_cast<qsizetype>(sizeof(quint64)))
        {
            const double x = inner.ReadBe32() * METERS_PER_INCH;
            const double y = inner.ReadBe32() * METERS_PER_INCH;
            const bool isKnown = inner.ReadU8() == PER_METER;
            SetDensity(picture, isKnown ? x : 0, isKnown ? y : 0);
        }
        else if(name == "IDAT")
        {
            picture.data += data;
        }
    }
    if(picture.width == 0 || picture.height == 0)
    {
        return std::nullopt;
    }
    if(!canCopy)
    {
        SplitAlpha(file, picture);
        return picture;
    }
    const int channels = color == COLOR ? PALETTE_COLOR_SIZE : 1;
    QByteArray space = color == COLOR ? "/DeviceRGB" : "/DeviceGray";
    if(color == PALETTE)
    {
        space = "[/Indexed /DeviceRGB " + QByteArray::number(palette.size() / PALETTE_COLOR_SIZE - 1) + " <" + palette.toHex() + ">]";
    }
    picture.entries = "/Filter /FlateDecode /DecodeParms <</Predictor 15 /Colors " + QByteArray::number(channels) + " /BitsPerComponent " + QByteArray::number(depth) + " /Columns " + QByteArray::number(picture.width) + ">> /BitsPerComponent " + QByteArray::number(depth) + " /ColorSpace " + space;
    return picture;
}

}

std::optional<NPdfPicture> NPdfPicture::Read(const QByteArray& file)
{
    std::optional<NPdfPicture> picture;
    try
    {
        if(file.startsWith("\xFF\xD8\xFF"))
        {
            picture = ReadJpeg(file);
        }
        else if(file.startsWith(QByteArrayView("\0\0\0\x0CjP  ", 8)))
        {
            picture = ReadJpeg2000(file);
        }
        else if(file.startsWith("\x89PNG\r\n\x1A\n"))
        {
            picture = ReadPng(file);
        }
    }
    catch(const NArchiveError&)
    {
        picture.reset(); // a damaged file
    }
    return picture;
}

}
