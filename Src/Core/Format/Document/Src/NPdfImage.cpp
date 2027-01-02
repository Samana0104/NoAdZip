#include "NPdfImage.h"

#include <QtEndian>

#include "NArchiveEntry.h"
#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NFaxDecoder.h"
#include "NJbig2Decoder.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr unsigned WIDE_BITS = 16;
constexpr quint8 FULL = 255;

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

[[nodiscard]] QByteArray ToBytes(const std::vector<quint8>& data)
{
    return { reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()) };
}

void Invert(QByteArray& data)
{
    for(char& byte : data)
    {
        byte = static_cast<char>(~byte);
    }
}

// A number of 1 to 16 bits in a row
[[nodiscard]] quint32 ReadChannel(const char* row, size_t index, unsigned depth)
{
    quint32 value = 0;
    if(depth == WIDE_BITS)
    {
        value = qFromBigEndian<quint16>(row + index * 2);
    }
    else
    {
        const size_t bit = index * depth;
        value = static_cast<quint8>(row[bit / BYTE_BITS]) >> (BYTE_BITS - depth - bit % BYTE_BITS) & ((1U << depth) - 1);
    }
    return value;
}

[[nodiscard]] std::vector<double> ReadNumbers(const NPdfFile& file, const NPdfValue& list)
{
    std::vector<double> numbers;
    const NPdfValue items = file.Resolve(list);
    for(const NPdfValue& item : items.GetItems())
    {
        numbers.push_back(file.Resolve(item).GetNumber());
    }
    return numbers;
}

[[nodiscard]] bool IsPhoto(const QByteArray& filter)
{
    return filter == "DCTDecode" || filter == "DCT" || filter == "JPXDecode";
}

}

NPdfImage::NPdfImage(NPdfFilePtr file, const quint32 number, NPdfValue resources)
    : file(std::move(file))
    , object(this->file->Read(number))
    , resources(std::move(resources))
    , filter(ReadFilter(*this->file, this->object.value))
{
}

QByteArray NPdfImage::ReadFilter(const NPdfFile& file, const NPdfValue& map)
{
    const NPdfValue filters = file.Get(map, "Filter");
    const QByteArray last = filters.GetKind() != NPdfKind::LIST ? filters.GetBytes() : filters.GetItems().empty() ? QByteArray()
                                                                                                                  : file.Resolve(filters.GetItems().back()).GetBytes();
    return last;
}

QString NPdfImage::GetSuffix() const
{
    return !IsPhoto(this->filter) ? QStringLiteral("png") : this->filter == "JPXDecode" ? QStringLiteral("jp2")
                                                                                        : QStringLiteral("jpg");
}

qint64 NPdfImage::GetSize() const
{
    const NPdfValue filters = this->file->Get(this->object.value, "Filter");
    const bool isStored = IsPhoto(this->filter) && filters.GetItems().size() <= 1 && this->file->GetTrailer().Get("Encrypt").GetKind() == NPdfKind::NOTHING;
    return isStored ? this->object.dataSize : NArchiveEntry::UNKNOWN_SIZE;
}

NPdfObject NPdfImage::FindMask() const
{
    NPdfObject mask = this->file->Follow(this->object.value.Get("SMask"));
    if(!mask.HasStream())
    {
        mask = this->file->Follow(this->object.value.Get("Mask"));
    }
    return mask;
}

quint32 NPdfImage::GetMask() const
{
    const NPdfObject mask = FindMask();
    const auto getSide = [this](const NPdfObject& picture, QByteArrayView name)
    {
        const qint64 side = this->file->Get(picture.value, name).GetInteger();
        return side;
    };
    const bool isSame = getSide(mask, "Width") == getSide(this->object, "Width") && getSide(mask, "Height") == getSide(this->object, "Height");
    const bool isInside = isSame && !IsPhoto(this->filter) && !IsPhoto(ReadFilter(*this->file, mask.value));
    return mask.HasStream() && !isInside ? mask.number : 0;
}

NPdfImage::NRows NPdfImage::ReadRows(const NPdfFile& file, const NPdfObject& object)
{
    constexpr qint64 MAX_SIDE = 1 << 24;
    const qint64 width = file.Get(object.value, "Width").GetInteger();
    const qint64 height = file.Get(object.value, "Height").GetInteger();
    if(width <= 0 || width > MAX_SIDE || height <= 0 || height > MAX_SIDE)
    {
        ThrowDamaged();
    }
    NRows rows;
    rows.width = static_cast<quint32>(width);
    rows.height = static_cast<quint32>(height);
    const bool isMask = file.Get(object.value, "ImageMask").IsTrue();
    rows.depth = isMask ? 1 : static_cast<unsigned>(file.Get(object.value, "BitsPerComponent").GetInteger(BYTE_BITS));
    rows.colors = isMask ? NPdfValue() : object.value.Get("ColorSpace");
    const NPdfData unpacked = file.Unpack(object);
    if(unpacked.filter == "CCITTFaxDecode" || unpacked.filter == "CCF")
    {
        const NPdfValue& settings = unpacked.settings;
        const qint64 kind = settings.Get("K").GetInteger();
        NFaxDecoder decoder(ToSpan(unpacked.bytes), { .kind = kind < 0 ? NFaxDecoder::NKind::PAGE : kind == 0 ? NFaxDecoder::NKind::ROWS
                                                                                                              : NFaxDecoder::NKind::MIXED,
                                                      .width = static_cast<quint32>(std::clamp<qint64>(settings.Get("Columns").GetInteger(1728), 1, MAX_SIDE)),
                                                      .height = rows.height,
                                                      .isByteAligned = settings.Get("EncodedByteAlign").IsTrue() });
        rows.data = ToBytes(decoder.Decode());
        rows.depth = 1;
        if(!settings.Get("BlackIs1").IsTrue())
        {
            Invert(rows.data);
        }
    }
    else if(unpacked.filter == "JBIG2Decode")
    {
        NJbig2Decoder decoder(rows.width, rows.height);
        const NPdfObject shared = file.Follow(unpacked.settings.Get("JBIG2Globals"));
        const QByteArray sharedData = shared.HasStream() ? file.UnpackAll(shared) : QByteArray();
        decoder.Read(ToSpan(sharedData));
        decoder.Read(ToSpan(unpacked.bytes));
        rows.data = ToBytes(decoder.GetPage().Cut(0, 0, rows.width, rows.height).Pack());
        rows.depth = 1;
        Invert(rows.data);
    }
    else if(!unpacked.filter.isEmpty())
    {
        ThrowUnsupported(QString::fromLatin1(unpacked.filter));
    }
    else
    {
        rows.data = unpacked.bytes;
    }
    const bool isKnown = rows.depth == 1 || rows.depth == 2 || rows.depth == 4 || rows.depth == BYTE_BITS || rows.depth == WIDE_BITS;
    if(!isKnown)
    {
        ThrowDamaged();
    }
    return rows;
}

std::vector<quint8> NPdfImage::ReadAlpha(const quint32 width, const quint32 height) const
{
    const NPdfObject mask = FindMask();
    if(!mask.HasStream() || GetMask() != 0)
    {
        return {};
    }
    const bool isSoft = this->file->Follow(this->object.value.Get("SMask")).HasStream();
    NRows rows = ReadRows(*this->file, mask);
    const std::vector<double> range = ReadNumbers(*this->file, mask.value.Get("Decode"));
    const bool isInverted = (range.size() >= 2 && range[0] > range[1]) != !isSoft; // a hard mask has ones where nothing is drawn
    const size_t rowSize = (size_t{ width } * rows.depth + BYTE_BITS - 1) / BYTE_BITS;
    const size_t size = rowSize * height;
    if(size > NDocumentFiles::MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    rows.data.resize(static_cast<qsizetype>(size), '\0');
    std::vector<quint8> alpha(size_t{ width } * height);
    const quint32 most = (1U << rows.depth) - 1;
    for(size_t place = 0; place < alpha.size(); place++)
    {
        const quint32 value = ReadChannel(rows.data.constData() + place / width * rowSize, place % width, rows.depth) * FULL / most;
        alpha[place] = static_cast<quint8>(isInverted ? FULL - value : value);
    }
    return alpha;
}

QByteArray NPdfImage::Make() const
{
    using NType = NPdfColors::NType;
    if(IsPhoto(this->filter))
    {
        const QByteArray photo = this->file->Unpack(this->object).bytes;
        return photo;
    }
    NRows rows = ReadRows(*this->file, this->object);
    const NPdfColors colors(*this->file, rows.colors, this->resources);
    const size_t channels = colors.GetChannels();
    const size_t rowSize = (size_t{ rows.width } * channels * rows.depth + BYTE_BITS - 1) / BYTE_BITS;
    if(rowSize * rows.height > NDocumentFiles::MAX_SIZE || quint64{ rows.width } * rows.height * NPngImage::PIXEL_SIZE > 2 * NDocumentFiles::MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    rows.data.resize(static_cast<qsizetype>(rowSize * rows.height), '\0');

    // Where the numbers of each channel start and end
    const std::vector<double> range = ReadNumbers(*this->file, this->object.value.Get("Decode"));
    std::vector<std::pair<double, double>> ranges;
    bool isPlain = true;
    bool isInverted = colors.GetType() != NType::PALETTE;
    for(size_t channel = 0; channel < channels; channel++)
    {
        const std::pair<double, double> standard = colors.GetRange(channel, rows.depth);
        ranges.push_back(channel * 2 + 1 < range.size() ? std::pair<double, double>{ range[channel * 2], range[channel * 2 + 1] } : standard);
        isPlain = isPlain && ranges.back() == standard;
        isInverted = isInverted && ranges.back().first == standard.second && ranges.back().second == standard.first;
    }
    const std::vector<double> hidden = ReadNumbers(*this->file, this->object.value.Get("Mask")); // a color that is not drawn
    const bool hasHidden = hidden.size() >= 2 * channels;
    const std::vector<quint8> alpha = ReadAlpha(rows.width, rows.height);
    const bool isNative = colors.GetType() == NType::GRAY || colors.GetType() == NType::COLOR || colors.GetType() == NType::PALETTE;
    const bool canKeep = isNative && (isPlain || isInverted) && !hasHidden && alpha.empty() && (colors.GetType() == NType::GRAY || rows.depth >= BYTE_BITS || colors.GetType() == NType::PALETTE) && (colors.GetType() != NType::PALETTE || rows.depth <= BYTE_BITS);
    NPngRows picture;
    picture.width = rows.width;
    picture.height = rows.height;
    QByteArray png;
    if(canKeep)
    {
        if(isInverted)
        {
            Invert(rows.data);
        }
        picture.depth = rows.depth;
        picture.color = colors.GetType() == NType::GRAY ? NPngRows::NColor::GRAY : colors.GetType() == NType::COLOR ? NPngRows::NColor::COLOR
                                                                                                                    : NPngRows::NColor::PALETTE;
        picture.palette = colors.GetPalette().left((qsizetype{ 3 } << rows.depth));
        picture.rows = ToSpan(rows.data);
        png = NPngImage::Make(picture);
        return png;
    }

    const size_t pixelSize = hasHidden || !alpha.empty() ? NPngImage::PIXEL_SIZE : 3;
    std::vector<quint8> pixels(size_t{ rows.width } * rows.height * pixelSize);
    std::vector<quint32> numbers(channels);
    std::vector<quint32> lastNumbers;
    std::vector<double> values(channels);
    NPdfColors::NColor color{};
    const double most = static_cast<double>((1U << rows.depth) - 1);
    size_t place = 0;
    for(quint32 y = 0; y < rows.height; y++)
    {
        const char* const row = rows.data.constData() + rowSize * y;
        for(quint32 x = 0; x < rows.width; x++)
        {
            bool isHidden = hasHidden;
            for(size_t channel = 0; channel < channels; channel++)
            {
                numbers[channel] = ReadChannel(row, x * channels + channel, rows.depth);
                values[channel] = ranges[channel].first + numbers[channel] / most * (ranges[channel].second - ranges[channel].first);
                isHidden = isHidden && numbers[channel] >= hidden[channel * 2] && numbers[channel] <= hidden[channel * 2 + 1];
            }
            if(numbers != lastNumbers)
            {
                color = colors.Convert(values); // can be slow
                lastNumbers = numbers;
            }
            std::ranges::copy(color, pixels.begin() + static_cast<ptrdiff_t>(place * pixelSize));
            if(pixelSize == NPngImage::PIXEL_SIZE)
            {
                pixels[place * pixelSize + 3] = isHidden ? 0 : alpha.empty() ? FULL
                                                                             : alpha[place];
            }
            place++;
        }
    }
    picture.color = NPngRows::NColor::COLOR;
    picture.rows = pixels;
    png = pixelSize == NPngImage::PIXEL_SIZE ? NPngImage::Make(rows.width, rows.height, pixels) : NPngImage::Make(picture);
    return png;
}

}
