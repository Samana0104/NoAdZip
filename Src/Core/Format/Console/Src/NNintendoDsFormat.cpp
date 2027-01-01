#include "NNintendoDsFormat.h"

#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NNitroFiles.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 0x200;

// A program in the cartridge, and where the console puts it
struct NProgram
{
    quint32 offset = 0;
    quint32 entry = 0;
    quint32 address = 0;
    quint32 size = 0;
};

[[nodiscard]] NProgram ReadProgram(NByteParser& header)
{
    NProgram program;
    program.offset = header.ReadLe32();
    program.entry = header.ReadLe32();
    program.address = header.ReadLe32();
    program.size = header.ReadLe32();
    return program;
}

[[nodiscard]] QString ToHex(quint32 value)
{
    const QString text = QStringLiteral("0x%1").arg(value, 8, 16, QLatin1Char('0'));
    return text;
}

// 32 x 32 pixels in 8 x 8 tiles, with 16 colors
[[nodiscard]] QByteArray MakeIcon(const QByteArray& banner)
{
    constexpr quint32 ICON_SIZE = 32;
    constexpr size_t TILE_SIZE = 8;
    constexpr size_t TILES_IN_ROW = ICON_SIZE / TILE_SIZE;
    constexpr quint64 PIXELS_START = 0x20;
    constexpr quint64 PIXELS_SIZE = 0x200;
    NByteParser parser(banner);
    parser.Seek(PIXELS_START);
    const QByteArray packed = parser.ReadBytes(PIXELS_SIZE);
    std::array<quint16, 16> colors{};
    for(quint16& color : colors)
    {
        color = parser.ReadLe16();
    }
    std::vector<quint8> pixels(ICON_SIZE * ICON_SIZE * NPngImage::PIXEL_SIZE);
    for(size_t index = 0; index < ICON_SIZE * ICON_SIZE; index++)
    {
        const size_t tile = index / (TILE_SIZE * TILE_SIZE);
        const size_t x = tile % TILES_IN_ROW * TILE_SIZE + index % TILE_SIZE;
        const size_t y = tile / TILES_IN_ROW * TILE_SIZE + index / TILE_SIZE % TILE_SIZE;
        const quint8 pair = static_cast<quint8>(packed.at(static_cast<qsizetype>(index / 2)));
        const size_t number = index % 2 == 0 ? pair & 0xF : pair >> 4;
        const auto widen = [color = colors[number]](int shift)
        {
            const int value = (color >> shift) & 0x1F;
            return static_cast<quint8>(value << 3 | value >> 2);
        };
        quint8* const pixel = pixels.data() + (y * ICON_SIZE + x) * NPngImage::PIXEL_SIZE;
        pixel[0] = widen(0);
        pixel[1] = widen(5);
        pixel[2] = widen(10);
        pixel[3] = number == 0 ? 0 : 0xFF;
    }
    const QByteArray png = NPngImage::Make(ICON_SIZE, ICON_SIZE, pixels);
    return png;
}

class NCartridgeParser final
{
public:
    explicit NCartridgeParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint8 HAS_DSI_PART = 2;
        NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
        const QByteArray title = NGamePack::ReadName(header, 12);
        const QByteArray gameCode = NGamePack::ReadName(header, 4);
        const QByteArray makerCode = NGamePack::ReadName(header, 2);
        const quint8 unitCode = header.ReadU8();
        header.Seek(0x1E);
        const quint8 version = header.ReadU8();
        header.Seek(0x20);
        const NProgram arm9 = ReadProgram(header);
        const NProgram arm7 = ReadProgram(header);
        const NExtent names = ReadExtent(header);
        const NExtent places = ReadExtent(header);
        const NExtent overlays9 = ReadExtent(header);
        const NExtent overlays7 = ReadExtent(header);
        header.Skip(8);
        const quint32 bannerStart = header.ReadLe32();

        this->notes = QStringLiteral("Title: %1\nGame code: %2\nMaker code: %3\nVersion: %4\n").arg(NNameDecoder::Decode(title), QString::fromLatin1(gameCode), QString::fromLatin1(makerCode)).arg(version);
        NGamePack::AddStored(*this->reader, this->file, QStringLiteral("header.bin"), { 0, HEADER_SIZE });
        AddProgram(QStringLiteral("arm9.bin"), arm9);
        AddProgram(QStringLiteral("arm7.bin"), arm7);
        if(unitCode & HAS_DSI_PART)
        {
            AddDsiPrograms();
        }
        const QByteArray placeTable = this->file->ReadBlock(places.offset, places.size);
        this->isUsed.resize(static_cast<size_t>(places.size / PLACE_SIZE));
        AddOverlays(overlays9, placeTable, QStringLiteral("overlay9"));
        AddOverlays(overlays7, placeTable, QStringLiteral("overlay7"));
        AddBanner(bannerStart);
        NGamePack::AddText(*this->reader, QStringLiteral("header.txt"), this->notes.toUtf8());

        std::vector<bool> isNamed(this->isUsed.size());
        if(names.size > 0)
        {
            isNamed = this->files.AddTree(this->file, this->file->ReadBlock(names.offset, names.size), placeTable, 0, QStringLiteral("data/"));
        }
        for(size_t number = 0; number < isNamed.size(); number++)
        {
            const NExtent data = GetPlace(placeTable, number);
            if(!isNamed[number] && !this->isUsed[number] && data.size > 0)
            {
                this->files.AddData(this->file, QStringLiteral("unnamed/%1").arg(number, 4, 10, QLatin1Char('0')), data, false);
            }
        }
        return std::move(this->reader);
    }

private:
    static constexpr quint64 PLACE_SIZE = 8;

    [[nodiscard]] static NExtent ReadExtent(NByteParser& header)
    {
        NExtent extent;
        extent.offset = header.ReadLe32();
        extent.size = header.ReadLe32();
        return extent;
    }

    [[nodiscard]] static NExtent GetPlace(const QByteArray& places, quint64 number)
    {
        NByteParser parser(places);
        parser.Seek(number * PLACE_SIZE);
        const quint64 start = parser.ReadLe32();
        const quint64 end = parser.ReadLe32();
        if(end < start)
        {
            ThrowDamaged();
        }
        return { start, end - start };
    }

    // The code comes without anything that says where it belongs, so header.txt has the addresses.
    void AddProgram(const QString& name, const NProgram& program)
    {
        if(program.size > 0)
        {
            this->notes += QStringLiteral("%1: address %2, entry %3, offset in the file %4\n").arg(name, ToHex(program.address), ToHex(program.entry), ToHex(program.offset));
            this->files.AddProgram(this->file, name, { program.offset, program.size });
        }
    }

    void AddDsiPrograms()
    {
        constexpr quint64 PROGRAMS_START = 0x1C0;
        NByteParser header(this->file->ReadBlock(PROGRAMS_START, HEADER_SIZE - PROGRAMS_START));
        for(const QString& name : { QStringLiteral("arm9i.bin"), QStringLiteral("arm7i.bin") })
        {
            NProgram program = ReadProgram(header);
            program.entry = program.address;
            if(program.offset + quint64{ program.size } <= this->file->GetSize())
            {
                AddProgram(name, program);
            }
        }
    }

    void AddOverlays(const NExtent& table, const QByteArray& places, const QString& folder)
    {
        constexpr quint64 OVERLAY_SIZE = 32;
        if(table.size > 0)
        {
            NGamePack::AddStored(*this->reader, this->file, folder + QStringLiteral(".bin"), table); // where the console puts them
        }
        NByteParser parser(this->file->ReadBlock(table.offset, table.size));
        while(parser.GetLeft() >= OVERLAY_SIZE)
        {
            const quint32 number = parser.ReadLe32();
            const quint32 address = parser.ReadLe32();
            parser.Skip(16);
            const quint32 fileNumber = parser.ReadLe32();
            parser.Skip(4);
            if(fileNumber >= this->isUsed.size())
            {
                ThrowDamaged();
            }
            const QString name = folder + QStringLiteral("/overlay_%1.bin").arg(number, 4, 10, QLatin1Char('0'));
            this->isUsed[fileNumber] = true;
            this->notes += QStringLiteral("%1: address %2\n").arg(name, ToHex(address));
            this->files.AddProgram(this->file, name, GetPlace(places, fileNumber));
        }
    }

    void AddBanner(quint32 start)
    {
        constexpr quint64 TITLES_START = 0x240;
        constexpr quint64 TITLE_SIZE = 0x100;
        constexpr quint16 WITH_CHINESE = 2;
        constexpr quint16 WITH_KOREAN = 3;
        if(start == 0 || start >= this->file->GetSize())
        {
            return;
        }
        const quint16 version = NByteParser(this->file->ReadBlock(start, 2)).ReadLe16();
        std::vector<const char*> languages{ "Japanese", "English", "French", "German", "Italian", "Spanish" };
        const quint8 kind = static_cast<quint8>(version);
        if(kind >= WITH_CHINESE)
        {
            languages.push_back("Chinese");
        }
        if(kind >= WITH_KOREAN)
        {
            languages.push_back("Korean");
        }
        const QByteArray banner = this->file->ReadBlock(start, TITLES_START + languages.size() * TITLE_SIZE);
        NByteParser titles(banner);
        titles.Seek(TITLES_START);
        for(const char* const language : languages)
        {
            const QString title = NNameDecoder::DecodeUtf16(titles.ReadBytes(TITLE_SIZE)).section(QChar(u'\0'), 0, 0);
            this->notes += QStringLiteral("Title (%1): %2\n").arg(QLatin1StringView(language), QString(title).replace(QLatin1Char('\n'), QStringLiteral(" / ")));
        }
        NGamePack::AddText(*this->reader, QStringLiteral("banner.bin"), banner);
        NGamePack::AddText(*this->reader, QStringLiteral("icon.png"), MakeIcon(banner));
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NNitroFiles files{ *this->reader };
    std::vector<bool> isUsed; // files that are overlays
    QString notes;
};

}

QStringList NNintendoDsFormat::GetSuffixes() const
{
    return { QStringLiteral("nds"), QStringLiteral("dsi"), QStringLiteral("srl") };
}

bool NNintendoDsFormat::IsMatch(const NFileReader& file) const
{
    // The checksum of the logo is the same in every cartridge.
    constexpr quint64 LOGO_CHECKSUM_START = 0x15C;
    constexpr quint64 HEADER_FIELD_START = 0x84; // the size of the header itself
    const QByteArray checksum = file.Peek(LOGO_CHECKSUM_START, 2);
    const QByteArray headerSize = file.Peek(HEADER_FIELD_START, 4);
    const bool isMatch = checksum == QByteArrayLiteral("\x56\xCF") && headerSize.endsWith(QByteArrayLiteral("\0\0"));
    return isMatch;
}

NArchiveReaderPtr NNintendoDsFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NCartridgeParser(file).Parse();
    return reader;
}

}
