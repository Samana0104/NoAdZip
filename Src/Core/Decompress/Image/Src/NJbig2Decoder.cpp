#include "NJbig2Decoder.h"

#include "NArchiveError.h"
#include "NFaxDecoder.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr unsigned WORD_BITS = 16;
constexpr unsigned LONG_BITS = 32;
constexpr quint32 UNKNOWN = 0xFFFFFFFF;
constexpr qint64 MAX_SIDE = 65535; // of a letter
constexpr quint32 MAX_SYMBOLS = 1 << 22;
constexpr unsigned USER_CODES = 3; // the table is a part of the file

enum class NType : quint8
{
    SYMBOLS = 0,
    TEXT = 4,
    TEXT_NOW = 6,
    TEXT_LOSSLESS = 7,
    PATTERNS = 16,
    HALFTONE = 20,
    HALFTONE_NOW = 22,
    HALFTONE_LOSSLESS = 23,
    POINTS = 36,
    POINTS_NOW = 38,
    POINTS_LOSSLESS = 39,
    CHANGES = 40,
    CHANGES_NOW = 42,
    CHANGES_LOSSLESS = 43,
    PAGE = 48,
    CODES = 53
};

// The bits that are needed for numbers below count
[[nodiscard]] unsigned CountBits(size_t count)
{
    return count <= 1 ? 0 : static_cast<unsigned>(std::bit_width(count - 1));
}

[[nodiscard]] qint64 Require(std::optional<qint64> value)
{
    if(!value)
    {
        ThrowDamaged();
    }
    return *value;
}

[[nodiscard]] NBitPicture ReadFax(std::span<const quint8> data, quint32 width, quint32 height, size_t& used)
{
    NFaxDecoder decoder(data, { .kind = NFaxDecoder::NKind::PAGE, .width = width, .height = height });
    const std::vector<quint8> rows = width > 0 && height > 0 ? decoder.Decode() : std::vector<quint8>();
    used = decoder.GetUsed();
    return { width, height, rows };
}

}

NJbig2Decoder::NJbig2Decoder(quint32 width, quint32 height)
    : width(width)
    , height(height)
{
}

const NBitPicture& NJbig2Decoder::GetPage() const
{
    return this->page;
}

void NJbig2Decoder::Read(std::span<const quint8> data)
{
    while(!data.empty())
    {
        data = data.subspan(ReadSegment(data));
    }
}

void NJbig2Decoder::CountWork(const NBitPicture& picture)
{
    constexpr quint64 MAX_WORK = IS_FUZZING ? 1ULL << 25 : 1ULL << 29; // in pixels
    this->work += quint64{ picture.GetWidth() } * picture.GetHeight() + 1;
    if(this->work > MAX_WORK)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

// Returns the size of the segment.
size_t NJbig2Decoder::ReadSegment(std::span<const quint8> data)
{
    constexpr quint32 TYPE_MASK = 0x3F;
    constexpr quint32 LONG_PAGE = 0x40;
    constexpr quint32 MANY_LINKS = 7;
    constexpr quint32 MAX_LINKS = 65536;
    constexpr quint32 BYTE_LIMIT = 256;
    constexpr quint32 WORD_LIMIT = 65536;
    NJbig2Bits head(data);
    const NSegmentPtr segment = std::make_shared<NSegment>();
    segment->number = head.Read(LONG_BITS);
    const quint32 flags = head.Read(BYTE_BITS);
    segment->type = static_cast<quint8>(flags & TYPE_MASK);
    quint32 count = head.Read(3);
    if(count == MANY_LINKS)
    {
        count = head.Read(LONG_BITS - 3);
        if(count > MAX_LINKS)
        {
            ThrowDamaged();
        }
        head.Skip((count + BYTE_BITS) / BYTE_BITS);
    }
    else
    {
        static_cast<void>(head.Read(BYTE_BITS - 3));
    }
    const unsigned linkBits = segment->number <= BYTE_LIMIT ? BYTE_BITS : segment->number <= WORD_LIMIT ? WORD_BITS
                                                                                                        : LONG_BITS;
    for(quint32 link = 0; link < count; link++)
    {
        segment->links.push_back(head.Read(linkBits));
    }
    static_cast<void>(head.Read((flags & LONG_PAGE) != 0 ? LONG_BITS : BYTE_BITS));
    const quint32 size = head.Read(LONG_BITS);
    const std::span<const quint8> rest = head.GetRest();
    size_t used = size;
    if(size == UNKNOWN)
    {
        // The data ends with a mark and the number of rows.
        constexpr size_t REGION_SIZE = 18;
        constexpr size_t MARK_SIZE = 2;
        const bool isFax = rest.size() >= REGION_SIZE && (rest[REGION_SIZE - 1] & 1) != 0;
        const std::array<quint8, MARK_SIZE> mark = isFax ? std::array<quint8, MARK_SIZE>{ 0, 0 } : std::array<quint8, MARK_SIZE>{ 0xFF, 0xAC };
        const auto found = std::ranges::search(rest.subspan(std::min(rest.size(), REGION_SIZE)), mark);
        used = static_cast<size_t>(found.begin() - rest.begin()) + MARK_SIZE + sizeof(quint32);
    }
    used = std::min(used, rest.size());
    ReadContent(*segment, rest.first(used));
    this->segments.insert(segment->number, segment);
    return data.size() - rest.size() + used;
}

void NJbig2Decoder::ReadContent(NSegment& segment, std::span<const quint8> data)
{
    NJbig2Bits head(data);
    switch(static_cast<NType>(segment.type))
    {
    case NType::SYMBOLS:
        ReadSymbols(segment, head);
        break;
    case NType::TEXT:
    case NType::TEXT_NOW:
    case NType::TEXT_LOSSLESS:
        ReadText(segment, head);
        break;
    case NType::PATTERNS:
        ReadPatterns(segment, head);
        break;
    case NType::HALFTONE:
    case NType::HALFTONE_NOW:
    case NType::HALFTONE_LOSSLESS:
        ReadHalftone(segment, head);
        break;
    case NType::POINTS:
    case NType::POINTS_NOW:
    case NType::POINTS_LOSSLESS:
        ReadPoints(segment, head);
        break;
    case NType::CHANGES:
    case NType::CHANGES_NOW:
    case NType::CHANGES_LOSSLESS:
        ReadChanges(segment, head);
        break;
    case NType::PAGE:
        ReadPage(data);
        break;
    case NType::CODES:
        segment.codes = std::make_shared<const NJbig2Codes>(NJbig2Codes::Read(data));
        break;
    default:
        break; // ends of pages and stripes, and notes
    }
}

void NJbig2Decoder::ReadPage(std::span<const quint8> data)
{
    constexpr quint32 BLACK_FLAG = 4;
    NJbig2Bits head(data);
    const quint32 newWidth = head.Read(LONG_BITS);
    const quint32 newHeight = head.Read(LONG_BITS);
    static_cast<void>(head.Read(LONG_BITS)); // points per meter
    static_cast<void>(head.Read(LONG_BITS));
    const quint32 flags = head.Read(BYTE_BITS);
    if(!this->hasPage)
    {
        this->page = NBitPicture(newWidth, newHeight == UNKNOWN ? this->height : newHeight, (flags & BLACK_FLAG) != 0 ? 1 : 0);
        this->hasPage = true;
    }
}

NJbig2Decoder::NRegion NJbig2Decoder::ReadRegion(NJbig2Bits& head)
{
    constexpr quint32 MIX_MASK = 7;
    NRegion region;
    region.width = head.Read(LONG_BITS);
    region.height = head.Read(LONG_BITS);
    region.x = head.Read(LONG_BITS);
    region.y = head.Read(LONG_BITS);
    region.mix = static_cast<NBitPicture::NMix>(std::min(head.Read(BYTE_BITS) & MIX_MASK, static_cast<quint32>(NBitPicture::NMix::REPLACE)));
    return region;
}

NJbig2Regions::NPlaces NJbig2Decoder::ReadPlaces(NJbig2Bits& head, size_t count)
{
    NJbig2Regions::NPlaces places{};
    for(size_t place = 0; place < count; place++)
    {
        places[place].x = static_cast<qint8>(head.Read(BYTE_BITS));
        places[place].y = static_cast<qint8>(head.Read(BYTE_BITS));
    }
    return places;
}

void NJbig2Decoder::Finish(NSegment& segment, const NRegion& region, NBitPicture picture)
{
    const NType type = static_cast<NType>(segment.type);
    const bool isLater = type == NType::TEXT || type == NType::HALFTONE || type == NType::POINTS || type == NType::CHANGES;
    CountWork(picture);
    if(isLater)
    {
        segment.region = std::make_shared<const NBitPicture>(std::move(picture));
        return;
    }
    if(!this->hasPage)
    {
        this->page = NBitPicture(this->width, this->height);
        this->hasPage = true;
    }
    this->page.Draw(picture, region.x, region.y, region.mix);
}

NJbig2Decoder::NPictures NJbig2Decoder::GetSymbols(const NSegment& segment) const
{
    NPictures symbols;
    for(const quint32 link : segment.links)
    {
        const NSegmentPtr other = this->segments.value(link);
        if(other != nullptr)
        {
            symbols.insert(symbols.end(), other->symbols.begin(), other->symbols.end());
        }
        if(symbols.size() > MAX_SYMBOLS)
        {
            ThrowDamaged();
        }
    }
    return symbols;
}

const NJbig2Codes& NJbig2Decoder::GetCodes(const NSegment& segment, size_t& next) const
{
    size_t index = 0;
    for(const quint32 link : segment.links)
    {
        const NSegmentPtr other = this->segments.value(link);
        if(other != nullptr && other->codes != nullptr)
        {
            if(index == next)
            {
                next++;
                return *other->codes;
            }
            index++;
        }
    }
    ThrowDamaged();
}

void NJbig2Decoder::ReadPoints(NSegment& segment, NJbig2Bits& head)
{
    constexpr size_t MANY_PLACES = 4;
    const NRegion region = ReadRegion(head);
    const quint32 flags = head.Read(BYTE_BITS);
    NBitPicture picture;
    if((flags & 1) != 0)
    {
        size_t used = 0;
        picture = ReadFax(head.GetRest(), region.width, region.height, used);
    }
    else
    {
        NJbig2Regions::NPoints settings{ .width = region.width, .height = region.height, .layout = flags >> 1 & 3, .canRepeat = (flags >> 3 & 1) != 0 };
        settings.places = ReadPlaces(head, settings.layout == 0 ? MANY_PLACES : 1);
        NMqDecoder decoder(head.GetRest());
        NJbig2Regions::NContexts contexts(NJbig2Regions::POINT_CONTEXTS);
        picture = NJbig2Regions::ReadPoints(decoder, contexts, settings);
    }
    Finish(segment, region, std::move(picture));
}

void NJbig2Decoder::ReadChanges(NSegment& segment, NJbig2Bits& head)
{
    const NRegion region = ReadRegion(head);
    const quint32 flags = head.Read(BYTE_BITS);
    NJbig2Regions::NChanges settings{ .width = region.width, .height = region.height, .layout = flags & 1, .canRepeat = (flags >> 1 & 1) != 0 };
    settings.places = ReadPlaces(head, settings.layout == 0 ? 2 : 0);
    NPicturePtr original;
    for(const quint32 link : segment.links)
    {
        const NSegmentPtr other = this->segments.value(link);
        original = other != nullptr && other->region != nullptr ? other->region : original;
    }
    if(original == nullptr)
    {
        original = std::make_shared<const NBitPicture>(this->page.Cut(region.x, region.y, region.width, region.height));
    }
    settings.original = original.get();
    NMqDecoder decoder(head.GetRest());
    NJbig2Regions::NContexts contexts(NJbig2Regions::CHANGE_CONTEXTS);
    Finish(segment, region, NJbig2Regions::ReadChanges(decoder, contexts, settings));
}

void NJbig2Decoder::ReadPatterns(NSegment& segment, NJbig2Bits& head)
{
    const quint32 flags = head.Read(BYTE_BITS);
    const quint32 patternWidth = head.Read(BYTE_BITS);
    const quint32 patternHeight = head.Read(BYTE_BITS);
    const quint32 last = head.Read(LONG_BITS);
    if(last >= MAX_SYMBOLS || patternWidth == 0 || patternHeight == 0)
    {
        ThrowDamaged();
    }
    const quint32 allWidth = (last + 1) * patternWidth;
    NBitPicture all;
    if((flags & 1) != 0)
    {
        size_t used = 0;
        all = ReadFax(head.GetRest(), allWidth, patternHeight, used);
    }
    else
    {
        const NJbig2Regions::NPoints settings{ .width = allWidth, .height = patternHeight, .layout = flags >> 1 & 3, .places = { { { -static_cast<qint32>(patternWidth), 0 }, { -3, -1 }, { 2, -2 }, { -2, -2 } } } };
        NMqDecoder decoder(head.GetRest());
        NJbig2Regions::NContexts contexts(NJbig2Regions::POINT_CONTEXTS);
        all = NJbig2Regions::ReadPoints(decoder, contexts, settings);
    }
    CountWork(all);
    for(quint32 pattern = 0; pattern <= last; pattern++)
    {
        segment.symbols.push_back(std::make_shared<const NBitPicture>(all.Cut(qint64{ pattern } * patternWidth, 0, patternWidth, patternHeight)));
    }
}

// Shades of gray: each place in a grid has the number of a pattern.
void NJbig2Decoder::ReadHalftone(NSegment& segment, NJbig2Bits& head)
{
    constexpr quint32 LAST_MIX = static_cast<quint32>(NBitPicture::NMix::REPLACE);
    const NRegion region = ReadRegion(head);
    const quint32 flags = head.Read(BYTE_BITS);
    const quint32 gridWidth = head.Read(LONG_BITS);
    const quint32 gridHeight = head.Read(LONG_BITS);
    const qint64 gridX = static_cast<qint32>(head.Read(LONG_BITS));
    const qint64 gridY = static_cast<qint32>(head.Read(LONG_BITS));
    const qint64 stepX = head.Read(WORD_BITS);
    const qint64 stepY = head.Read(WORD_BITS);
    const NPictures patterns = GetSymbols(segment);
    if(patterns.empty())
    {
        ThrowDamaged();
    }
    const bool isFax = (flags & 1) != 0;
    const unsigned layout = flags >> 1 & 3;
    const bool hasSkip = (flags >> 3 & 1) != 0;
    const NBitPicture::NMix mix = static_cast<NBitPicture::NMix>(std::min(flags >> 4 & 7, LAST_MIX));
    const auto getPlace = [=](quint32 column, quint32 row)
    {
        const qint64 x = (gridX + row * stepY + column * stepX) >> BYTE_BITS;
        const qint64 y = (gridY + row * stepX - column * stepY) >> BYTE_BITS;
        return std::pair<qint64, qint64>{ x, y };
    };

    NBitPicture skip;
    if(hasSkip)
    {
        skip = NBitPicture(gridWidth, gridHeight);
        for(quint32 row = 0; row < gridHeight; row++)
        {
            for(quint32 column = 0; column < gridWidth; column++)
            {
                const auto [x, y] = getPlace(column, row);
                const bool isOutside = x + patterns.front()->GetWidth() <= 0 || x >= region.width || y + patterns.front()->GetHeight() <= 0 || y >= region.height;
                skip.GetRow(row)[column] = isOutside ? 1 : 0;
            }
        }
    }
    // The bits of the numbers come as pictures, starting with the highest one.
    const unsigned planes = CountBits(patterns.size());
    NBitPicture previous(gridWidth, gridHeight);
    std::vector<quint32> numbers(size_t{ gridWidth } * gridHeight);
    std::span<const quint8> rest = head.GetRest();
    NMqDecoder decoder(rest);
    NJbig2Regions::NContexts contexts(NJbig2Regions::POINT_CONTEXTS);
    const NJbig2Regions::NPoints settings{ .width = gridWidth, .height = gridHeight, .layout = layout, .places = { { { layout <= 1 ? 3 : 2, -1 }, { -3, -1 }, { 2, -2 }, { -2, -2 } } }, .skip = hasSkip ? &skip : nullptr };
    for(unsigned plane = 0; plane < planes; plane++)
    {
        NBitPicture points;
        if(isFax)
        {
            size_t used = 0;
            points = ReadFax(rest, gridWidth, gridHeight, used);
            rest = rest.subspan(used);
        }
        else
        {
            points = NJbig2Regions::ReadPoints(decoder, contexts, settings);
        }
        CountWork(points);
        points.Draw(previous, 0, 0, NBitPicture::NMix::XOR);
        for(size_t place = 0; place < numbers.size(); place++)
        {
            numbers[place] = numbers[place] << 1 | points.GetRow(0)[place];
        }
        previous = std::move(points);
    }
    NBitPicture picture(region.width, region.height, static_cast<quint8>(flags >> 7 & 1));
    for(size_t place = 0; place < numbers.size(); place++)
    {
        const auto [x, y] = getPlace(static_cast<quint32>(place % gridWidth), static_cast<quint32>(place / gridWidth));
        const NBitPicture& pattern = *patterns[std::min<size_t>(numbers[place], patterns.size() - 1)];
        CountWork(pattern);
        picture.Draw(pattern, x, y, mix);
    }
    Finish(segment, region, std::move(picture));
}

void NJbig2Decoder::ReadSymbols(NSegment& segment, NJbig2Bits& head)
{
    constexpr size_t MANY_PLACES = 4;
    const quint32 flags = head.Read(WORD_BITS);
    const bool isHuffman = (flags & 1) != 0;
    const bool isChanged = (flags >> 1 & 1) != 0;
    const unsigned pointLayout = flags >> 10 & 3;
    const unsigned changeLayout = flags >> 12 & 1;
    const NJbig2Regions::NPlaces pointPlaces = isHuffman ? NJbig2Regions::NPlaces{} : ReadPlaces(head, pointLayout == 0 ? MANY_PLACES : 1);
    const NJbig2Regions::NPlaces changePlaces = isChanged && changeLayout == 0 ? ReadPlaces(head, 2) : NJbig2Regions::NPlaces{};
    const quint32 exportCount = head.Read(LONG_BITS);
    const quint32 newCount = head.Read(LONG_BITS);
    NPictures symbols = GetSymbols(segment);
    const size_t oldCount = symbols.size();
    if(newCount > MAX_SYMBOLS || exportCount > oldCount + newCount)
    {
        ThrowDamaged();
    }

    size_t nextCodes = 0;
    const auto choose = [&](unsigned number, size_t first)
    {
        const NJbig2Codes* const codes = number == USER_CODES ? &GetCodes(segment, nextCodes) : &NJbig2Codes::GetStandard(first + number);
        return codes;
    };
    const NJbig2Codes& plainCodes = NJbig2Codes::GetStandard(1);
    const NJbig2Codes* heightCodes = nullptr;
    const NJbig2Codes* widthCodes = nullptr;
    const NJbig2Codes* sizeCodes = nullptr;
    const NJbig2Codes* countCodes = nullptr;
    if(isHuffman)
    {
        heightCodes = choose(flags >> 2 & 3, 4);
        widthCodes = choose(flags >> 4 & 3, 2);
        sizeCodes = choose((flags >> 6 & 1) != 0 ? USER_CODES : 0, 1);
        countCodes = choose((flags >> 7 & 1) != 0 ? USER_CODES : 0, 1);
    }

    NJbig2Regions::NContexts pointContexts(NJbig2Regions::POINT_CONTEXTS);
    NJbig2Regions::NContexts changeContexts(NJbig2Regions::CHANGE_CONTEXTS);
    if((flags >> 8 & 1) != 0 && !segment.links.empty())
    {
        const NSegmentPtr other = this->segments.value(segment.links.back());
        if(other != nullptr && !other->pointContexts.empty())
        {
            pointContexts = other->pointContexts;
            changeContexts = other->changeContexts;
        }
    }
    NJbig2Bits bits(head.GetRest());
    NMqDecoder decoder(head.GetRest());
    const NInput input{ .arithmetic = isHuffman ? nullptr : &decoder, .bits = isHuffman ? &bits : nullptr };
    NMqNumbers heightNumbers;
    NMqNumbers widthNumbers;
    NMqNumbers countNumbers;
    NMqNumbers exportNumbers;
    NTextNumbers textNumbers;
    const auto read = [&input](const NJbig2Codes* codes, NMqNumbers& numbers)
    {
        return input.bits != nullptr ? codes->Decode(*input.bits) : numbers.Decode(*input.arithmetic);
    };

    NText text{ .isHuffman = isHuffman, .isChanged = true, .layout = changeLayout, .places = changePlaces };
    text.symbolBits = std::max(CountBits(oldCount + newCount), isHuffman ? 1U : 0U);
    text.symbols = &symbols;
    textNumbers.symbol.resize(size_t{ 1 } << text.symbolBits);
    std::optional<NJbig2Codes> symbolCodes;
    if(isHuffman && isChanged)
    {
        std::vector<NJbig2Codes::NLine> lines;
        for(size_t symbol = 0; symbol < oldCount + newCount; symbol++)
        {
            lines.push_back({ static_cast<qint64>(symbol), static_cast<quint8>(text.symbolBits), 0 });
        }
        symbolCodes.emplace(std::move(lines));
        text.symbolCodes = &*symbolCodes;
        text.first = &NJbig2Codes::GetStandard(6);
        text.step = &NJbig2Codes::GetStandard(8);
        text.line = &NJbig2Codes::GetStandard(11);
        text.changes.fill(&NJbig2Codes::GetStandard(15));
        text.changeSize = &plainCodes;
    }

    qint64 symbolHeight = 0;
    while(symbols.size() < oldCount + newCount)
    {
        symbolHeight += Require(read(heightCodes, heightNumbers));
        qint64 symbolWidth = 0;
        qint64 rowWidth = 0;
        std::vector<quint32> widths; // of letters that are stored side by side
        for(std::optional<qint64> change = read(widthCodes, widthNumbers); change; change = read(widthCodes, widthNumbers))
        {
            symbolWidth += *change;
            rowWidth += symbolWidth;
            if(symbols.size() + widths.size() >= oldCount + newCount || symbolWidth < 0 || symbolWidth > MAX_SIDE || symbolHeight < 0 || symbolHeight > MAX_SIDE || rowWidth > UNKNOWN)
            {
                ThrowDamaged();
            }
            text.width = static_cast<quint32>(symbolWidth);
            text.height = static_cast<quint32>(symbolHeight);
            if(isHuffman && !isChanged)
            {
                widths.push_back(text.width);
                continue;
            }
            NPicturePtr symbol;
            if(!isChanged)
            {
                symbol = std::make_shared<const NBitPicture>(NJbig2Regions::ReadPoints(decoder, pointContexts, { .width = text.width, .height = text.height, .layout = pointLayout, .places = pointPlaces }));
            }
            else
            {
                const qint64 count = Require(read(countCodes, countNumbers));
                if(count < 0 || count > MAX_SYMBOLS)
                {
                    ThrowDamaged();
                }
                text.count = static_cast<quint32>(count);
                if(count != 1)
                {
                    symbol = std::make_shared<const NBitPicture>(DrawText(text, textNumbers, changeContexts, input));
                }
                else
                {
                    // One letter that is almost like another one
                    size_t number = 1;
                    if(isHuffman)
                    {
                        number = bits.Read(text.symbolBits);
                    }
                    else
                    {
                        for(unsigned bit = 0; bit < text.symbolBits; bit++)
                        {
                            number = number << 1 | decoder.Decode(textNumbers.symbol[number]);
                        }
                        number -= size_t{ 1 } << text.symbolBits;
                    }
                    if(number >= symbols.size())
                    {
                        ThrowDamaged();
                    }
                    NJbig2Regions::NChanges settings{ .width = text.width, .height = text.height, .layout = changeLayout, .places = changePlaces, .original = symbols[number].get() };
                    settings.moveX = Require(read(text.changes[2], textNumbers.changes[2]));
                    settings.moveY = Require(read(text.changes[3], textNumbers.changes[3]));
                    if(isHuffman)
                    {
                        const qint64 size = Require(plainCodes.Decode(bits));
                        bits.Align();
                        NMqDecoder part(bits.GetRest());
                        symbol = std::make_shared<const NBitPicture>(NJbig2Regions::ReadChanges(part, changeContexts, settings));
                        bits.Skip(static_cast<size_t>(size));
                    }
                    else
                    {
                        symbol = std::make_shared<const NBitPicture>(NJbig2Regions::ReadChanges(decoder, changeContexts, settings));
                    }
                }
            }
            CountWork(*symbol);
            symbols.push_back(std::move(symbol));
        }
        if(isHuffman && !isChanged)
        {
            const size_t size = static_cast<size_t>(Require(sizeCodes->Decode(bits)));
            bits.Align();
            const quint32 allWidth = static_cast<quint32>(rowWidth);
            const quint32 allHeight = static_cast<quint32>(symbolHeight);
            size_t used = 0;
            const size_t plainSize = (size_t{ allWidth } + BYTE_BITS - 1) / BYTE_BITS * allHeight;
            const NBitPicture all = size == 0 ? NBitPicture(allWidth, allHeight, bits.GetRest()) : ReadFax(bits.GetRest().first(std::min(size, bits.GetRest().size())), allWidth, allHeight, used);
            bits.Skip(size == 0 ? plainSize : size);
            CountWork(all);
            qint64 x = 0;
            for(const quint32 symbol : widths)
            {
                symbols.push_back(std::make_shared<const NBitPicture>(all.Cut(x, 0, symbol, allHeight)));
                x += symbol;
            }
        }
        this->work++;
    }

    // Lengths of runs say which letters other segments can use.
    size_t place = 0;
    bool isExported = false;
    size_t emptyRuns = 0;
    while(place < symbols.size())
    {
        const qint64 run = Require(read(&plainCodes, exportNumbers));
        emptyRuns = run == 0 ? emptyRuns + 1 : 0;
        if(run < 0 || static_cast<size_t>(run) > symbols.size() - place || emptyRuns > 4)
        {
            ThrowDamaged();
        }
        if(isExported)
        {
            segment.symbols.insert(segment.symbols.end(), symbols.begin() + static_cast<ptrdiff_t>(place), symbols.begin() + static_cast<ptrdiff_t>(place) + run);
        }
        place += static_cast<size_t>(run);
        isExported = !isExported;
    }
    if((flags >> 9 & 1) != 0)
    {
        segment.pointContexts = std::move(pointContexts);
        segment.changeContexts = std::move(changeContexts);
    }
}

// The sizes of the codes for the letters are packed themselves.
std::vector<NJbig2Codes::NLine> NJbig2Decoder::ReadSymbolCodes(NJbig2Bits& bits, size_t count)
{
    constexpr size_t RUN_CODES = 35;
    constexpr unsigned SIZE_BITS = 4;
    constexpr qint64 REPEAT = 32;
    constexpr qint64 SHORT_GAP = 33;
    std::vector<NJbig2Codes::NLine> runLines;
    for(size_t code = 0; code < RUN_CODES; code++)
    {
        runLines.push_back({ static_cast<qint64>(code), static_cast<quint8>(bits.Read(SIZE_BITS)), 0 });
    }
    const NJbig2Codes runs(std::move(runLines));
    std::vector<NJbig2Codes::NLine> lines;
    while(lines.size() < count)
    {
        const qint64 code = Require(runs.Decode(bits));
        quint8 size = 0;
        quint32 repeats = 1;
        if(code < REPEAT)
        {
            size = static_cast<quint8>(code);
        }
        else if(code == REPEAT)
        {
            if(lines.empty())
            {
                ThrowDamaged();
            }
            size = lines.back().codeBits;
            repeats = bits.Read(2) + 3;
        }
        else
        {
            repeats = code == SHORT_GAP ? bits.Read(3) + 3 : bits.Read(7) + 11;
        }
        for(quint32 repeat = 0; repeat < repeats && lines.size() < count; repeat++)
        {
            lines.push_back({ static_cast<qint64>(lines.size()), size, 0 });
        }
    }
    bits.Align();
    return lines;
}

void NJbig2Decoder::ReadText(NSegment& segment, NJbig2Bits& head)
{
    constexpr unsigned OFFSET_BITS = 5;
    const NRegion region = ReadRegion(head);
    const quint32 flags = head.Read(WORD_BITS);
    const NPictures symbols = GetSymbols(segment);
    NText text;
    text.isHuffman = (flags & 1) != 0;
    text.isChanged = (flags >> 1 & 1) != 0;
    text.width = region.width;
    text.height = region.height;
    text.stripBits = flags >> 2 & 3;
    text.corner = flags >> 4 & 3;
    text.isTurned = (flags >> 6 & 1) != 0;
    text.mix = static_cast<NBitPicture::NMix>(flags >> 7 & 3);
    text.fill = static_cast<quint8>(flags >> 9 & 1);
    text.offset = flags >> 10 & ((1 << OFFSET_BITS) - 1);
    text.offset -= text.offset >= 1 << (OFFSET_BITS - 1) ? 1 << OFFSET_BITS : 0;
    text.layout = flags >> 15 & 1;
    text.symbols = &symbols;
    if(text.isHuffman)
    {
        const quint32 tables = head.Read(WORD_BITS);
        size_t next = 0;
        const auto choose = [&](unsigned shift, size_t first)
        {
            const unsigned number = tables >> shift & 3;
            const NJbig2Codes* const codes = number == USER_CODES ? &GetCodes(segment, next) : &NJbig2Codes::GetStandard(first + number);
            return codes;
        };
        text.first = choose(0, 6);
        text.step = choose(2, 8);
        text.line = choose(4, 11);
        for(size_t change = 0; change < text.changes.size(); change++)
        {
            text.changes[change] = choose(static_cast<unsigned>(6 + 2 * change), 14);
        }
        text.changeSize = (tables >> 14 & 1) != 0 ? &GetCodes(segment, next) : &NJbig2Codes::GetStandard(1);
    }
    if(text.isChanged && text.layout == 0)
    {
        text.places = ReadPlaces(head, 2);
    }
    text.count = head.Read(LONG_BITS);
    NJbig2Bits bits(head.GetRest());
    std::optional<NJbig2Codes> symbolCodes;
    NTextNumbers numbers;
    if(text.isHuffman)
    {
        symbolCodes.emplace(ReadSymbolCodes(bits, symbols.size()));
        text.symbolCodes = &*symbolCodes;
    }
    else
    {
        text.symbolBits = CountBits(symbols.size());
        numbers.symbol.resize(size_t{ 1 } << text.symbolBits);
    }
    NMqDecoder decoder(head.GetRest());
    NJbig2Regions::NContexts contexts(NJbig2Regions::CHANGE_CONTEXTS);
    Finish(segment, region, DrawText(text, numbers, contexts, { .arithmetic = text.isHuffman ? nullptr : &decoder, .bits = text.isHuffman ? &bits : nullptr }));
}

// Each strip is a line of letters, which go from left to right or from top to bottom.
NBitPicture NJbig2Decoder::DrawText(const NText& text, NTextNumbers& numbers, NJbig2Regions::NContexts& changeContexts, const NInput& input)
{
    enum class NCorner : quint8
    {
        BOTTOM_LEFT,
        TOP_LEFT,
        BOTTOM_RIGHT,
        TOP_RIGHT
    };
    const NCorner corner = static_cast<NCorner>(text.corner);
    const bool isRight = corner == NCorner::BOTTOM_RIGHT || corner == NCorner::TOP_RIGHT;
    const bool isBottom = corner == NCorner::BOTTOM_LEFT || corner == NCorner::BOTTOM_RIGHT;
    const auto read = [&input](const NJbig2Codes* codes, NMqNumbers& own)
    {
        return input.bits != nullptr ? codes->Decode(*input.bits) : own.Decode(*input.arithmetic);
    };
    NBitPicture picture(text.width, text.height, text.fill);
    const qint64 strip = qint64{ 1 } << text.stripBits;
    qint64 line = -Require(read(text.line, numbers.line)) * strip;
    qint64 first = 0;
    quint32 count = 0;
    while(count < text.count)
    {
        line += Require(read(text.line, numbers.line)) * strip;
        first += Require(read(text.first, numbers.first));
        qint64 place = first;
        while(true)
        {
            qint64 height = 0;
            if(text.stripBits > 0)
            {
                height = input.bits != nullptr ? input.bits->Read(text.stripBits) : Require(numbers.strip.Decode(*input.arithmetic));
            }
            size_t number = 1;
            if(input.bits != nullptr)
            {
                number = static_cast<size_t>(Require(text.symbolCodes->Decode(*input.bits)));
            }
            else
            {
                for(unsigned bit = 0; bit < text.symbolBits; bit++)
                {
                    number = number << 1 | input.arithmetic->Decode(numbers.symbol[number]);
                }
                number -= size_t{ 1 } << text.symbolBits;
            }
            if(number >= text.symbols->size())
            {
                ThrowDamaged();
            }
            NPicturePtr symbol = (*text.symbols)[number];
            const bool isChanged = text.isChanged && (input.bits != nullptr ? input.bits->Read(1) : Require(numbers.isChanged.Decode(*input.arithmetic))) != 0;
            if(isChanged)
            {
                symbol = ReadChanged(text, numbers, changeContexts, input, symbol);
            }
            const qint64 stepX = qint64{ symbol->GetWidth() } - 1;
            const qint64 stepY = qint64{ symbol->GetHeight() } - 1;
            const qint64 step = text.isTurned ? stepY : stepX;
            const bool isStepBefore = text.isTurned ? isBottom : isRight;
            place += isStepBefore ? step : 0;
            const qint64 x = (text.isTurned ? line + height : place) - (isRight ? stepX : 0);
            const qint64 y = (text.isTurned ? place : line + height) - (isBottom ? stepY : 0);
            CountWork(*symbol);
            picture.Draw(*symbol, x, y, text.mix);
            place += isStepBefore ? 0 : step;
            count++;
            const std::optional<qint64> next = read(text.step, numbers.step);
            if(!next)
            {
                break;
            }
            if(count >= text.count)
            {
                break;
            }
            place += *next + text.offset;
        }
    }
    return picture;
}

NJbig2Decoder::NPicturePtr NJbig2Decoder::ReadChanged(const NText& text, NTextNumbers& numbers, NJbig2Regions::NContexts& changeContexts, const NInput& input, const NPicturePtr& symbol)
{
    std::array<qint64, 4> changes{};
    for(size_t index = 0; index < changes.size(); index++)
    {
        changes[index] = Require(input.bits != nullptr ? text.changes[index]->Decode(*input.bits) : numbers.changes[index].Decode(*input.arithmetic));
    }
    const qint64 newWidth = symbol->GetWidth() + changes[0];
    const qint64 newHeight = symbol->GetHeight() + changes[1];
    if(newWidth < 0 || newWidth > MAX_SIDE || newHeight < 0 || newHeight > MAX_SIDE)
    {
        ThrowDamaged();
    }
    const NJbig2Regions::NChanges settings{ .width = static_cast<quint32>(newWidth),
                                            .height = static_cast<quint32>(newHeight),
                                            .layout = text.layout,
                                            .places = text.places,
                                            .original = symbol.get(),
                                            .moveX = (changes[0] >> 1) + changes[2],
                                            .moveY = (changes[1] >> 1) + changes[3] };
    NPicturePtr changed;
    if(input.bits != nullptr)
    {
        const size_t size = static_cast<size_t>(Require(text.changeSize->Decode(*input.bits)));
        input.bits->Align();
        NMqDecoder decoder(input.bits->GetRest());
        changed = std::make_shared<const NBitPicture>(NJbig2Regions::ReadChanges(decoder, changeContexts, settings));
        input.bits->Skip(size);
    }
    else
    {
        changed = std::make_shared<const NBitPicture>(NJbig2Regions::ReadChanges(*input.arithmetic, changeContexts, settings));
    }
    return changed;
}

}
