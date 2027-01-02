#include "NWebFont.h"

#include <QtEndian>

#include "NArchiveEntry.h"
#include "NArchiveError.h"
#include "NBrotliDecoder.h"
#include "NByteBuilder.h"
#include "NDocumentFiles.h"
#include "NFontGlyphs.h"
#include "NGamePack.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 44;
constexpr quint32 MAX_FONT = 512 * 1024 * 1024;
constexpr size_t ITEM_SIZE = 16; // of a table in the list of a font
constexpr size_t LIST_HEADER_SIZE = 12;

[[nodiscard]] consteval quint32 MakeName(const char (&text)[5])
{
    quint32 name = 0;
    for(size_t index = 0; index < 4; index++)
    {
        name = name << 8 | static_cast<quint8>(text[index]);
    }
    return name;
}

// A number with seven bits in each byte
[[nodiscard]] quint32 ReadNumber(NByteParser& parser)
{
    constexpr int MAX_BYTES = 5;
    constexpr quint8 HAS_MORE = 0x80;
    quint64 value = 0;
    for(int index = 0; index < MAX_BYTES; index++)
    {
        const quint8 byte = parser.ReadU8();
        value = value << 7 | (byte & ~HAS_MORE & 0xFF);
        if((byte & HAS_MORE) == 0)
        {
            break;
        }
        if(index == MAX_BYTES - 1)
        {
            ThrowDamaged();
        }
    }
    if(value > MAX_FONT)
    {
        ThrowDamaged();
    }
    return static_cast<quint32>(value);
}

[[nodiscard]] NInputPtr MakePart(const QByteArray& data)
{
    NInputPtr input = MakeInput(std::make_unique<NMemorySource>(data));
    return input;
}

}

const std::array<quint32, 63> NWebFont::KNOWN_TABLES{
    MakeName("cmap"), MakeName("head"), MakeName("hhea"), MakeName("hmtx"), MakeName("maxp"), MakeName("name"), MakeName("OS/2"), MakeName("post"), //
    MakeName("cvt "), MakeName("fpgm"), MakeName("glyf"), MakeName("loca"), MakeName("prep"), MakeName("CFF "), MakeName("VORG"), MakeName("EBDT"), //
    MakeName("EBLC"), MakeName("gasp"), MakeName("hdmx"), MakeName("kern"), MakeName("LTSH"), MakeName("PCLT"), MakeName("VDMX"), MakeName("vhea"), //
    MakeName("vmtx"), MakeName("BASE"), MakeName("GDEF"), MakeName("GPOS"), MakeName("GSUB"), MakeName("EBSC"), MakeName("JSTF"), MakeName("MATH"), //
    MakeName("CBDT"), MakeName("CBLC"), MakeName("COLR"), MakeName("CPAL"), MakeName("SVG "), MakeName("sbix"), MakeName("acnt"), MakeName("avar"), //
    MakeName("bdat"), MakeName("bloc"), MakeName("bsln"), MakeName("cvar"), MakeName("fdsc"), MakeName("feat"), MakeName("fmtx"), MakeName("fvar"), //
    MakeName("gvar"), MakeName("hsty"), MakeName("just"), MakeName("lcar"), MakeName("mort"), MakeName("morx"), MakeName("opbd"), MakeName("prop"), //
    MakeName("trak"), MakeName("Zapf"), MakeName("Silf"), MakeName("Glat"), MakeName("Gloc"), MakeName("Feat"), MakeName("Sill")
};

bool NWebFont::IsMatch(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    const quint32 mark = head.size() == static_cast<qsizetype>(HEADER_SIZE) ? qFromBigEndian<quint32>(head.constData()) : 0;
    return mark == MARK || mark == NEW_MARK;
}

NWebFont::NWebFont(const NFileReaderPtr& file)
    : file(file)
{
    constexpr quint64 MAX_LIST = 16 * 1024 * 1024;
    NByteParser parser(file->ReadBlock(0, std::min(file->GetSize(), MAX_LIST)));
    this->isNew = parser.ReadBe32() == NEW_MARK;
    this->kind = parser.ReadBe32();
    parser.Skip(sizeof(quint32)); // the size of the file
    const size_t tableCount = parser.ReadBe16();
    parser.Skip(sizeof(quint16));
    this->fontSize = parser.ReadBe32();
    this->packedSize = this->isNew ? parser.ReadBe32() : 0;
    parser.Skip(sizeof(quint32)); // the version
    this->info.offset = parser.ReadBe32();
    this->info.size = parser.ReadBe32();
    parser.Skip(sizeof(quint32)); // its size without packing
    this->privateData.offset = parser.ReadBe32();
    this->privateData.size = parser.ReadBe32();
    if(this->fontSize > MAX_FONT)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    ReadTables(parser, tableCount);
    if(this->isNew && this->kind == COLLECTION)
    {
        ReadFonts(parser);
    }
    else
    {
        NFont font{ this->kind, std::vector<size_t>(tableCount) };
        std::iota(font.tables.begin(), font.tables.end(), size_t{ 0 });
        this->fonts.push_back(std::move(font));
    }
    this->listEnd = parser.GetPos();
}

void NWebFont::ReadTables(NByteParser& parser, const size_t count)
{
    constexpr quint8 NUMBER_MASK = 0x3F;
    constexpr quint8 HAS_NAME = 0x3F;
    constexpr int VERSION_SHIFT = 6;
    constexpr quint8 UNCHANGED_GLYPHS = 3;
    quint64 offset = 0;
    for(size_t index = 0; index < count; index++)
    {
        NTable table;
        if(!this->isNew)
        {
            table.name = parser.ReadBe32();
            table.offset = parser.ReadBe32();
            table.packedSize = parser.ReadBe32();
            table.size = parser.ReadBe32();
            parser.Skip(sizeof(quint32)); // its sum, which is made again
            offset += table.size;
        }
        else
        {
            const quint8 flags = parser.ReadU8();
            const quint8 number = flags & NUMBER_MASK;
            table.name = number == HAS_NAME ? parser.ReadBe32() : KNOWN_TABLES[number];
            const quint8 version = flags >> VERSION_SHIFT;
            const bool isGlyphs = table.name == GLYPHS || table.name == PLACES;
            table.isChanged = isGlyphs ? version != UNCHANGED_GLYPHS : version != 0;
            if(table.isChanged && ((isGlyphs && version != 0) || (!isGlyphs && (table.name != METRICS || version != 1))))
            {
                ThrowUnsupported(QStringLiteral("WOFF2"));
            }
            table.size = ReadNumber(parser);
            table.packedSize = table.isChanged ? ReadNumber(parser) : table.size;
            table.offset = static_cast<quint32>(offset);
            offset += table.packedSize;
        }
        if(offset > MAX_FONT)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        this->tables.push_back(table);
    }
}

void NWebFont::ReadFonts(NByteParser& parser)
{
    parser.Skip(sizeof(quint32)); // the version
    const size_t count = NFontGlyphs::ReadShort(parser);
    for(size_t index = 0; index < count; index++)
    {
        NFont font;
        const size_t tableCount = NFontGlyphs::ReadShort(parser);
        font.kind = parser.ReadBe32();
        for(size_t item = 0; item < tableCount; item++)
        {
            font.tables.push_back(NFontGlyphs::ReadShort(parser));
            if(font.tables.back() >= this->tables.size())
            {
                ThrowDamaged();
            }
        }
        this->fonts.push_back(std::move(font));
    }
}

QString NWebFont::GetSuffix() const
{
    return this->kind == COLLECTION ? QStringLiteral("ttc") : this->kind == WITH_CURVES ? QStringLiteral("otf")
                                                                                        : QStringLiteral("ttf");
}

qint64 NWebFont::GetSize() const
{
    return this->isNew ? NArchiveEntry::UNKNOWN_SIZE : static_cast<qint64>(this->fontSize);
}

NExtent NWebFont::GetPrivateData() const
{
    return this->privateData;
}

QByteArray NWebFont::ReadInfo() const
{
    constexpr quint64 MAX_INFO = 16 * 1024 * 1024;
    QByteArray text;
    if(this->info.size == 0)
    {
        return text;
    }
    const QByteArray packed = this->file->ReadBlock(this->info.offset, std::min(this->info.size, MAX_INFO));
    if(this->isNew)
    {
        NBrotliDecoder decoder(MakePart(packed));
        text = NGamePack::ReadAll(decoder, MAX_INFO);
    }
    else
    {
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(packed));
        text = NGamePack::ReadAll(*source, MAX_INFO);
    }
    return text;
}

std::vector<QByteArray> NWebFont::UnpackTables() const
{
    std::vector<QByteArray> data;
    for(const NTable& table : this->tables)
    {
        QByteArray bytes = this->file->ReadBlock(table.offset, table.packedSize);
        if(table.packedSize < table.size)
        {
            const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(bytes));
            bytes = NGamePack::ReadAll(*source, table.size);
        }
        if(bytes.size() != static_cast<qsizetype>(table.size))
        {
            ThrowDamaged();
        }
        data.push_back(bytes);
    }
    return data;
}

std::vector<QByteArray> NWebFont::UnpackNewTables() const
{
    NBrotliDecoder decoder(MakePart(this->file->ReadBlock(this->listEnd, this->packedSize)));
    std::vector<QByteArray> data;
    for(const NTable& table : this->tables)
    {
        QByteArray bytes;
        constexpr quint32 STEP = 1024 * 1024; // The size may be wrong, so the memory grows with the data.
        while(bytes.size() < static_cast<qsizetype>(table.packedSize))
        {
            const qsizetype start = bytes.size();
            const quint32 count = std::min(STEP, table.packedSize - static_cast<quint32>(start));
            bytes.resize(start + static_cast<qsizetype>(count));
            decoder.ReadExact(reinterpret_cast<quint8*>(bytes.data() + start), count);
        }
        data.push_back(bytes);
    }

    // Tables that several fonts use are made only once.
    std::vector<bool> isDone(this->tables.size());
    for(const NFont& font : this->fonts)
    {
        const auto find = [&](const quint32 name)
        {
            const auto place = std::ranges::find(font.tables, name, [this](const size_t index)
                                                 {
                                                     return this->tables[index].name;
                                                 });
            return place == font.tables.end() ? std::optional<size_t>() : std::optional(*place);
        };
        const std::optional<size_t> glyphTable = find(GLYPHS);
        const std::optional<size_t> placeTable = find(PLACES);
        const std::optional<size_t> metricTable = find(METRICS);
        const bool hasChangedMetrics = metricTable && this->tables[*metricTable].isChanged && !isDone[*metricTable];
        const bool isChanged = glyphTable && this->tables[*glyphTable].isChanged;
        if(!isChanged)
        {
            if(hasChangedMetrics)
            {
                ThrowDamaged();
            }
            continue;
        }
        if(!placeTable || !this->tables[*placeTable].isChanged || isDone[*glyphTable] != isDone[*placeTable])
        {
            ThrowDamaged();
        }
        if(isDone[*glyphTable])
        {
            if(hasChangedMetrics)
            {
                ThrowUnsupported(QStringLiteral("WOFF2"));
            }
            continue;
        }
        const NFontGlyphs glyphs(data[*glyphTable]);
        if(hasChangedMetrics)
        {
            constexpr quint64 WIDTH_COUNT_POS = 34;
            const std::optional<size_t> header = find(MakeName("hhea"));
            if(!header)
            {
                ThrowDamaged();
            }
            NByteParser parser(data[*header]);
            parser.Seek(WIDTH_COUNT_POS);
            data[*metricTable] = glyphs.MakeMetrics(data[*metricTable], parser.ReadBe16());
            isDone[*metricTable] = true;
        }
        data[*glyphTable] = glyphs.GetGlyphs();
        data[*placeTable] = glyphs.GetPlaces();
        isDone[*glyphTable] = true;
        isDone[*placeTable] = true;
    }
    return data;
}

quint32 NWebFont::GetSum(const QByteArrayView table)
{
    quint32 sum = 0;
    for(qsizetype pos = 0; pos < table.size(); pos += sizeof(quint32))
    {
        std::array<char, sizeof(quint32)> word{};
        std::ranges::copy(table.sliced(pos, std::min<qsizetype>(sizeof(quint32), table.size() - pos)), word.begin());
        sum += qFromBigEndian<quint32>(word.data());
    }
    return sum;
}

QByteArray NWebFont::Join(const std::vector<QByteArray>& data) const
{
    constexpr quint32 COLLECTION_VERSION = 0x00010000;
    constexpr quint32 FONT_SUM = 0xB1B0AFBA; // of a font with the right sum in its head table
    constexpr size_t ALIGNMENT = 4;
    const bool isCollection = this->kind == COLLECTION;
    quint64 offset = isCollection ? LIST_HEADER_SIZE + this->fonts.size() * sizeof(quint32) : 0;
    NByteBuilder out;
    if(isCollection)
    {
        out.AddBe(COLLECTION);
        out.AddBe(COLLECTION_VERSION);
        out.AddBe(static_cast<quint32>(this->fonts.size()));
    }
    for(const NFont& font : this->fonts)
    {
        if(isCollection)
        {
            out.AddBe(static_cast<quint32>(offset));
        }
        offset += LIST_HEADER_SIZE + font.tables.size() * ITEM_SIZE;
    }
    std::vector<quint32> offsets;
    std::vector<quint32> sums;
    std::optional<size_t> sumPlace;
    for(size_t index = 0; index < data.size(); index++)
    {
        QByteArray table = data[index];
        const qsizetype sumPos = static_cast<qsizetype>(SUM_POS);
        if(this->tables[index].name == HEAD && table.size() >= sumPos + static_cast<qsizetype>(sizeof(quint32)))
        {
            table.replace(sumPos, sizeof(quint32), QByteArray(sizeof(quint32), '\0'));
            sumPlace = static_cast<size_t>(offset) + SUM_POS;
        }
        offsets.push_back(static_cast<quint32>(offset));
        sums.push_back(GetSum(table));
        offset += (static_cast<quint64>(table.size()) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }
    for(const NFont& font : this->fonts)
    {
        const auto count = static_cast<quint16>(font.tables.size());
        const auto power = static_cast<quint16>(count > 0 ? std::bit_width(count) - 1 : 0);
        const auto range = static_cast<quint16>(ITEM_SIZE << power);
        out.AddBe(font.kind);
        out.AddBe(count);
        out.AddBe(range);
        out.AddBe(power);
        out.AddBe(static_cast<quint16>(count * ITEM_SIZE - range));
        std::vector<size_t> sorted = font.tables;
        std::ranges::stable_sort(sorted, {}, [this](const size_t index)
                                 {
                                     return this->tables[index].name;
                                 });
        for(const size_t index : sorted)
        {
            out.AddBe(this->tables[index].name);
            out.AddBe(sums[index]);
            out.AddBe(offsets[index]);
            out.AddBe(static_cast<quint32>(data[index].size()));
        }
    }
    for(const QByteArray& table : data)
    {
        out.AddBytes(table);
        out.Pad(ALIGNMENT);
    }
    QByteArray font(reinterpret_cast<const char*>(out.GetBytes().data()), static_cast<qsizetype>(out.GetBytes().size()));
    if(sumPlace && !isCollection)
    {
        char* const place = font.data() + *sumPlace;
        std::memset(place, 0, sizeof(quint32));
        qToBigEndian(FONT_SUM - GetSum(font), place);
    }
    return font;
}

QByteArray NWebFont::Unpack() const
{
    const QByteArray font = Join(this->isNew ? UnpackNewTables() : UnpackTables());
    return font;
}

}
