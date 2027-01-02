#include "NWebFontWriter.h"

#include "NArchiveError.h"
#include "NBrotliEncoder.h"
#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NWebFont.h"
#include "NWebFontFormat.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

const QString FONT = QStringLiteral("font");
const QString INFO = QStringLiteral("fontInfo");
const QString PRIVATE = QStringLiteral("privateData");
constexpr size_t ALIGNMENT = 4;
constexpr quint32 LIST_HEADER_SIZE = 12;
constexpr quint32 ITEM_SIZE = 16;

struct NTable
{
    quint32 name = 0;
    quint32 offset = 0;
    quint32 size = 0;

    [[nodiscard]] bool operator==(const NTable& other) const = default;
};

struct NFont
{
    quint32 kind = 0;
    std::vector<size_t> tables;
};

// All fonts in a file, and the tables that they use. The places of the glyphs come right after the glyphs, as WOFF2 wants it.
class NFontFile final
{
public:
    explicit NFontFile(const QByteArray& bytes)
        : bytes(bytes)
    {
        NByteParser parser(bytes);
        this->kind = parser.ReadBe32();
        if(this->kind != NWebFont::COLLECTION)
        {
            ReadFont(0);
            return;
        }
        parser.Skip(sizeof(quint32)); // the version
        const quint32 count = parser.ReadBe32();
        for(quint32 index = 0; index < count; index++)
        {
            ReadFont(parser.ReadBe32());
        }
    }

    [[nodiscard]] quint32 GetKind() const
    {
        return this->kind;
    }

    [[nodiscard]] const std::vector<NFont>& GetFonts() const
    {
        return this->fonts;
    }

    [[nodiscard]] const std::vector<NTable>& GetTables() const
    {
        return this->tables;
    }

    [[nodiscard]] QByteArrayView GetData(const NTable& table) const
    {
        return QByteArrayView(this->bytes).sliced(table.offset, table.size);
    }

    // The size that the font has without packing
    [[nodiscard]] quint32 GetSize() const
    {
        quint64 size = this->kind == NWebFont::COLLECTION ? LIST_HEADER_SIZE + this->fonts.size() * sizeof(quint32) : 0;
        for(const NFont& font : this->fonts)
        {
            size += LIST_HEADER_SIZE + font.tables.size() * ITEM_SIZE;
        }
        for(const NTable& table : this->tables)
        {
            size += (quint64{ table.size } + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        }
        return static_cast<quint32>(size);
    }

private:
    void ReadFont(const quint32 offset)
    {
        constexpr std::array<quint32, 4> KINDS{ 0x00010000, NWebFont::WITH_CURVES, 0x74727565, 0x74797031 }; // the last two: true, typ1
        NByteParser parser(this->bytes);
        parser.Seek(offset);
        NFont font;
        font.kind = parser.ReadBe32();
        if(std::ranges::find(KINDS, font.kind) == KINDS.end())
        {
            ThrowUnsupported(FONT);
        }
        const size_t count = parser.ReadBe16();
        parser.Skip(3 * sizeof(quint16));
        std::vector<NTable> list;
        for(size_t index = 0; index < count; index++)
        {
            NTable table;
            table.name = parser.ReadBe32();
            parser.Skip(sizeof(quint32));
            table.offset = parser.ReadBe32();
            table.size = parser.ReadBe32();
            if(quint64{ table.offset } + table.size > static_cast<quint64>(this->bytes.size()))
            {
                ThrowDamaged();
            }
            list.push_back(table);
        }
        const auto places = std::ranges::find(list, NWebFont::PLACES, &NTable::name);
        const auto glyphs = std::ranges::find(list, NWebFont::GLYPHS, &NTable::name);
        const bool hasPair = places != list.end() && glyphs != list.end();
        for(const NTable& table : list)
        {
            if(hasPair && table.name == NWebFont::PLACES)
            {
                continue;
            }
            const auto known = std::ranges::find(this->tables, table);
            const auto index = static_cast<size_t>(known - this->tables.begin());
            const bool isPair = hasPair && table.name == NWebFont::GLYPHS;
            const bool isNew = known == this->tables.end() || (isPair && (index + 1 == this->tables.size() || this->tables[index + 1] != *places));
            const size_t place = isNew ? this->tables.size() : index;
            if(isNew)
            {
                this->tables.push_back(table);
            }
            font.tables.push_back(place);
            if(isPair)
            {
                if(isNew)
                {
                    this->tables.push_back(*places);
                }
                font.tables.push_back(place + 1);
            }
        }
        this->fonts.push_back(std::move(font));
    }

    QByteArray bytes;
    quint32 kind = 0;
    std::vector<NTable> tables;
    std::vector<NFont> fonts;
};

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArrayView bytes)
{
    return { reinterpret_cast<const quint8*>(bytes.data()), static_cast<size_t>(bytes.size()) };
}

// A number with seven bits in each byte
void AddNumber(NByteBuilder& out, const quint32 value)
{
    constexpr quint8 HAS_MORE = 0x80;
    const unsigned count = std::max((static_cast<unsigned>(std::bit_width(value)) + 6) / 7, 1U);
    for(unsigned index = count; index-- > 0;)
    {
        out.AddU8(static_cast<quint8>((value >> (index * 7) & 0x7F) | (index > 0 ? HAS_MORE : 0)));
    }
}

void AddShort(NByteBuilder& out, const size_t value)
{
    constexpr quint8 WHOLE = 253;
    if(value < WHOLE)
    {
        out.AddU8(static_cast<quint8>(value));
    }
    else
    {
        out.AddU8(WHOLE);
        out.AddBe(static_cast<quint16>(value));
    }
}

// The list of the tables, and their data
[[nodiscard]] NByteBuilder PackTables(const NFontFile& font, const quint32 start, const NPackLevel level)
{
    constexpr quint32 TABLE_ITEM_SIZE = 20;
    const std::vector<NTable>& tables = font.GetTables();
    std::vector<size_t> order(tables.size());
    std::iota(order.begin(), order.end(), size_t{ 0 });
    std::ranges::sort(order, {}, [&tables](const size_t index)
                      {
                          return tables[index].name;
                      });
    NByteBuilder list;
    NByteBuilder data;
    const size_t dataStart = start + tables.size() * TABLE_ITEM_SIZE;
    for(const size_t index : order)
    {
        const QByteArrayView plain = font.GetData(tables[index]);
        const std::vector<quint8> packed = NZlibEncoder::Pack(ToSpan(plain), level);
        const std::span<const quint8> bytes = packed.size() < static_cast<size_t>(plain.size()) ? std::span<const quint8>(packed) : ToSpan(plain);
        QByteArray counted = plain.toByteArray();
        if(tables[index].name == NWebFont::HEAD && counted.size() >= static_cast<qsizetype>(NWebFont::SUM_POS + sizeof(quint32)))
        {
            counted.replace(static_cast<qsizetype>(NWebFont::SUM_POS), sizeof(quint32), QByteArray(sizeof(quint32), '\0'));
        }
        list.AddBe(tables[index].name);
        list.AddBe(static_cast<quint32>(dataStart + data.GetBytes().size()));
        list.AddBe(static_cast<quint32>(bytes.size()));
        list.AddBe(static_cast<quint32>(plain.size()));
        list.AddBe(NWebFont::GetSum(counted));
        data.AddBytes(bytes);
        data.Pad(ALIGNMENT);
    }
    list.AddBytes(data.GetBytes());
    return list;
}

// The same for WOFF2, where all tables are packed together. packedSize: of them
[[nodiscard]] NByteBuilder PackNewTables(const NFontFile& font, const NPackLevel level, quint32& packedSize)
{
    constexpr quint8 UNCHANGED_GLYPHS = 3 << 6;
    constexpr quint8 HAS_NAME = 0x3F;
    constexpr quint32 COLLECTION_VERSION = 0x00010000;
    NByteBuilder list;
    NByteBuilder data;
    for(const NTable& table : font.GetTables())
    {
        const auto known = std::ranges::find(NWebFont::KNOWN_TABLES, table.name);
        const bool isGlyphs = table.name == NWebFont::GLYPHS || table.name == NWebFont::PLACES;
        const quint8 number = known == NWebFont::KNOWN_TABLES.end() ? HAS_NAME : static_cast<quint8>(known - NWebFont::KNOWN_TABLES.begin());
        list.AddU8(number | (isGlyphs ? UNCHANGED_GLYPHS : quint8{ 0 }));
        if(number == HAS_NAME)
        {
            list.AddBe(table.name);
        }
        AddNumber(list, table.size);
        data.AddBytes(ToSpan(font.GetData(table)));
    }
    if(font.GetKind() == NWebFont::COLLECTION)
    {
        list.AddBe(COLLECTION_VERSION);
        AddShort(list, font.GetFonts().size());
        for(const NFont& item : font.GetFonts())
        {
            AddShort(list, item.tables.size());
            list.AddBe(item.kind);
            for(const size_t index : item.tables)
            {
                AddShort(list, index);
            }
        }
    }
    const std::vector<quint8> packed = NBrotliEncoder::Pack(data.GetBytes(), level);
    packedSize = static_cast<quint32>(packed.size());
    list.AddBytes(packed);
    list.Pad(ALIGNMENT);
    return list;
}

}

QStringList NWebFontWriter::GetSuffixes() const
{
    return { QStringLiteral("woff"), QStringLiteral("woff2") };
}

QList<NPackSlot> NWebFontWriter::GetSlots(const QString& suffix) const
{
    QStringList fonts{ QStringLiteral("*.ttf"), QStringLiteral("*.otf") };
    if(suffix == QLatin1StringView("woff2"))
    {
        fonts.push_back(QStringLiteral("*.ttc"));
    }
    return {
        { FONT, NSlotKind::ONE_FILE, fonts, true, {}, {} },
        { INFO, NSlotKind::ONE_FILE, { NWebFontFormat::INFO_NAME }, false, {}, {} },
        { PRIVATE, NSlotKind::ONE_FILE, { NWebFontFormat::PRIVATE_NAME }, false, {}, {} },
    };
}

void NWebFontWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint16 VERSION = 1;
    const bool isNew = job.suffix == QLatin1StringView("woff2");
    const quint32 headerSize = isNew ? 48 : 44;
    const NFontFile font(input.Read(job.GetFile(FONT)));
    if(font.GetTables().size() > std::numeric_limits<quint16>::max() || (!isNew && font.GetKind() == NWebFont::COLLECTION))
    {
        ThrowUnsupported(FONT);
    }
    quint32 packedSize = 0;
    NByteBuilder tables = isNew ? PackNewTables(font, job.level, packedSize) : PackTables(font, headerSize, job.level);

    const NPackItem* const infoFile = job.FindFile(INFO);
    const NPackItem* const privateFile = job.FindFile(PRIVATE);
    const QByteArray info = infoFile ? input.Read(*infoFile) : QByteArray();
    const QByteArray privateData = privateFile ? input.Read(*privateFile) : QByteArray();
    const std::vector<quint8> packedInfo = info.isEmpty() ? std::vector<quint8>() : isNew ? NBrotliEncoder::Pack(ToSpan(info), job.level)
                                                                                          : NZlibEncoder::Pack(ToSpan(info), job.level);
    const auto infoStart = static_cast<quint32>(headerSize + tables.GetBytes().size());
    tables.AddBytes(packedInfo);
    if(!privateData.isEmpty())
    {
        tables.Pad(ALIGNMENT);
    }
    const auto privateStart = static_cast<quint32>(headerSize + tables.GetBytes().size());
    tables.AddBytes(privateData);

    NByteBuilder header;
    header.AddBe(isNew ? NWebFont::NEW_MARK : NWebFont::MARK);
    header.AddBe(font.GetKind());
    header.AddBe(static_cast<quint32>(headerSize + tables.GetBytes().size()));
    header.AddBe(static_cast<quint16>(font.GetTables().size()));
    header.AddBe(quint16{ 0 });
    header.AddBe(font.GetSize());
    if(isNew)
    {
        header.AddBe(packedSize);
    }
    header.AddBe(VERSION);
    header.AddBe(quint16{ 0 });
    header.AddBe(packedInfo.empty() ? 0U : infoStart);
    header.AddBe(static_cast<quint32>(packedInfo.size()));
    header.AddBe(static_cast<quint32>(info.size()));
    header.AddBe(privateData.isEmpty() ? 0U : privateStart);
    header.AddBe(static_cast<quint32>(privateData.size()));
    out.Write(header.GetBytes());
    out.Write(tables.GetBytes());
}

}
