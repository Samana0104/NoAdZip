#include "N3dsFormat.h"

#include <QSet>

#include "N3dsCipher.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NNestedReader.h"
#include "NNintendoBlock.h"
#include "NPngImage.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAGIC_START = 0x100; // behind the signature
constexpr quint64 MEDIA_UNIT = 0x200;
constexpr quint32 CIA_HEADER_SIZE = 0x2020;
constexpr quint32 NO_OFFSET = 0xFFFFFFFF; // in the lists of files

[[nodiscard]] quint64 Align(quint64 value, quint64 alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

[[nodiscard]] QString ReadUtf16(NByteParser& parser, quint64 size)
{
    const QString text = NNameDecoder::DecodeUtf16(parser.ReadBytes(size)).section(QChar(u'\0'), 0, 0);
    return text;
}

[[nodiscard]] NFileReaderPtr MakeView(const NFileReaderPtr& file, const NExtent& data)
{
    if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
    {
        ThrowDamaged();
    }
    const auto view = std::make_shared<NFileReader>(file, std::vector<NExtent>{ data });
    return view;
}

// The titles and the icon of a program (SMDH)
void AddIcon(NPackedReader& reader, const QByteArray& icon, const QString& prefix)
{
    constexpr quint64 TITLES_START = 8;
    constexpr quint64 SHORT_SIZE = 0x80;
    constexpr quint64 LONG_SIZE = 0x100;
    constexpr quint64 PICTURE_START = 0x24C0;
    constexpr quint32 PICTURE_SIZE = 48;
    constexpr size_t TILE_SIZE = 8;
    constexpr std::array LANGUAGES{ "Japanese", "English", "French", "German", "Italian", "Spanish", "Chinese (simplified)", "Korean", "Dutch", "Portuguese", "Russian", "Chinese (traditional)" };
    if(!icon.startsWith("SMDH") || icon.size() < static_cast<qsizetype>(PICTURE_START + quint64{ PICTURE_SIZE } * PICTURE_SIZE * 2))
    {
        return;
    }
    NByteParser parser(icon);
    parser.Seek(TITLES_START);
    QString titles;
    for(const char* const language : LANGUAGES)
    {
        const QString shortTitle = ReadUtf16(parser, SHORT_SIZE);
        const QString longTitle = ReadUtf16(parser, LONG_SIZE);
        const QString publisher = ReadUtf16(parser, SHORT_SIZE);
        if(!shortTitle.isEmpty() || !longTitle.isEmpty())
        {
            titles += QStringLiteral("%1: %2 (%3), %4\n").arg(QLatin1StringView(language), shortTitle, QString(longTitle).replace(QLatin1Char('\n'), QLatin1Char(' ')), publisher);
        }
    }
    NGamePack::AddText(reader, prefix + QStringLiteral("titles.txt"), titles.toUtf8());

    // 8 x 8 tiles, in which the bits of x and y take turns
    parser.Seek(PICTURE_START);
    std::vector<quint8> pixels(size_t{ PICTURE_SIZE } * PICTURE_SIZE * NPngImage::PIXEL_SIZE);
    for(size_t index = 0; index < size_t{ PICTURE_SIZE } * PICTURE_SIZE; index++)
    {
        const size_t tile = index / (TILE_SIZE * TILE_SIZE);
        size_t x = tile % (PICTURE_SIZE / TILE_SIZE) * TILE_SIZE;
        size_t y = tile / (PICTURE_SIZE / TILE_SIZE) * TILE_SIZE;
        for(size_t bit = 0; bit < 3; bit++)
        {
            x += (index >> (2 * bit) & 1) << bit;
            y += (index >> (2 * bit + 1) & 1) << bit;
        }
        const int color = parser.ReadLe16();
        const int red = color >> 11;
        const int green = (color >> 5) & 0x3F;
        const int blue = color & 0x1F;
        quint8* const pixel = pixels.data() + (y * PICTURE_SIZE + x) * NPngImage::PIXEL_SIZE;
        pixel[0] = static_cast<quint8>(red << 3 | red >> 2);
        pixel[1] = static_cast<quint8>(green << 2 | green >> 4);
        pixel[2] = static_cast<quint8>(blue << 3 | blue >> 2);
        pixel[3] = 0xFF;
    }
    NGamePack::AddText(reader, prefix + QStringLiteral("icon.png"), NPngImage::Make(PICTURE_SIZE, PICTURE_SIZE, pixels));
}

// The folders and files of a program (level 3 of RomFS)
class NRomTree final
{
public:
    NRomTree(NPackedReader& reader, NFileReaderPtr file)
        : reader(&reader)
        , file(std::move(file))
    {
    }

    void Read(const QString& prefix)
    {
        constexpr quint64 HEADER_SIZE = 0x28;
        NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
        header.Skip(12);
        const QByteArray folders = ReadTable(header);
        header.Skip(8);
        const QByteArray files = ReadTable(header);
        this->dataStart = header.ReadLe32();

        struct NFolder
        {
            quint32 offset;
            QString path;
        };
        std::vector<NFolder> open{ { 0, prefix } };
        QSet<quint32> visited;
        NByteParser parser(folders);
        while(!open.empty())
        {
            const NFolder folder = open.back();
            open.pop_back();
            if(visited.contains(folder.offset))
            {
                ThrowDamaged();
            }
            visited.insert(folder.offset);
            parser.Seek(folder.offset);
            parser.Skip(4);
            const quint32 next = parser.ReadLe32();
            const quint32 child = parser.ReadLe32();
            const quint32 firstFile = parser.ReadLe32();
            parser.Skip(4);
            const QString name = ReadUtf16(parser, parser.ReadLe32());
            QString path = folder.path;
            if(folder.offset != 0)
            {
                path += NProgramFile::CleanName(NGamePack::CleanPath(name));
                NArchiveEntry entry;
                entry.path = path;
                entry.isDirectory = true;
                this->reader->AddEntry(std::move(entry));
                path += QLatin1Char('/');
            }
            AddFiles(files, firstFile, path);
            if(next != NO_OFFSET && folder.offset != 0)
            {
                open.push_back({ next, folder.path });
            }
            if(child != NO_OFFSET)
            {
                open.push_back({ child, path });
            }
        }
    }

private:
    [[nodiscard]] QByteArray ReadTable(NByteParser& header) const
    {
        const quint64 offset = header.ReadLe32();
        const quint64 size = header.ReadLe32();
        const QByteArray table = this->file->ReadBlock(offset, size);
        return table;
    }

    void AddFiles(const QByteArray& files, quint32 offset, const QString& prefix)
    {
        constexpr quint64 ITEM_SIZE = 0x20;
        NByteParser parser(files);
        while(offset != NO_OFFSET)
        {
            this->fileCount++;
            if(this->fileCount > static_cast<quint64>(files.size()) / ITEM_SIZE)
            {
                ThrowDamaged(); // a loop
            }
            parser.Seek(offset);
            parser.Skip(4);
            offset = parser.ReadLe32();
            const quint64 start = parser.ReadLe64();
            const quint64 size = parser.ReadLe64();
            parser.Skip(4);
            const QString name = ReadUtf16(parser, parser.ReadLe32());
            if(start > this->file->GetSize())
            {
                ThrowDamaged();
            }
            NGamePack::AddStored(*this->reader, this->file, prefix + NProgramFile::CleanName(NGamePack::CleanPath(name)), { this->dataStart + start, size });
        }
    }

    NPackedReader* reader;
    NFileReaderPtr file;
    quint64 dataStart = 0;
    quint64 fileCount = 0;
};

// One program or manual (NCCH)
class NContentParser final
{
public:
    explicit NContentParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 HEADER_SIZE = 0x200;
        constexpr quint8 NOT_ENCRYPTED = 4;
        constexpr int MAX_UNIT_SHIFT = 16;
        const QByteArray headerData = this->file->ReadBlock(0, HEADER_SIZE);
        NByteParser header(headerData);
        header.Seek(MAGIC_START);
        if(header.ReadBytes(4) != "NCCH")
        {
            ThrowDamaged();
        }
        header.Seek(0x118);
        const quint64 programId = header.ReadLe64();
        header.Seek(0x150);
        const QByteArray productCode = NGamePack::ReadName(header, 16);
        header.Seek(0x180);
        const quint32 extendedSize = header.ReadLe32();
        header.Seek(0x18E);
        const int unitShift = header.ReadU8();
        const quint8 cryptoFlags = header.ReadU8();
        if(unitShift > MAX_UNIT_SHIFT)
        {
            ThrowDamaged();
        }
        this->unit = MEDIA_UNIT << unitShift;
        const NExtent plain = ReadExtent(header);
        const NExtent logo = ReadExtent(header);
        const NExtent programs = ReadExtent(header);
        const quint64 programHashSize = header.ReadLe32() * this->unit;
        header.Skip(4);
        const NExtent files = ReadExtent(header);
        header.Seek(0x1C0);
        const QByteArray programHash = header.ReadBytes(32);

        // Some tools decrypt the data and forget the mark.
        if(!(cryptoFlags & NOT_ENCRYPTED) && (programs.size == 0 || !this->file->Peek(programs.offset, 8).startsWith(".code")) && (files.size == 0 || this->file->Peek(files.offset, 4) != "IVFC"))
        {
            constexpr quint64 MAX_HASH_SIZE = 16ULL * 1024 * 1024;
            this->cipher.emplace(this->file, headerData);
            if(programs.size > 0 && programHashSize <= MAX_HASH_SIZE)
            {
                N3dsCipher::CheckHash(*OpenPart(N3dsCipher::NPart::PROGRAMS, programs, false), programHashSize, programHash);
            }
        }
        this->notes = QStringLiteral("Product code: %1\nProgram: %2\n").arg(QString::fromLatin1(productCode)).arg(programId, 16, 16, QLatin1Char('0'));
        NGamePack::AddStored(*this->reader, this->file, QStringLiteral("header.bin"), { 0, HEADER_SIZE });
        if(extendedSize > 0)
        {
            AddExtendedHeader(HEADER_SIZE);
        }
        AddPart(QStringLiteral("plain.txt"), plain);
        AddPart(QStringLiteral("logo.bin"), logo);
        if(programs.size > 0)
        {
            AddPrograms(programs);
        }
        NGamePack::AddText(*this->reader, QStringLiteral("header.txt"), this->notes.toUtf8());
        if(files.size > 0)
        {
            AddFiles(OpenPart(N3dsCipher::NPart::FILES, files, true));
        }
        return std::move(this->reader);
    }

private:
    [[nodiscard]] NFileReaderPtr OpenPart(N3dsCipher::NPart part, const NExtent& data, bool isNewKey) const
    {
        NFileReaderPtr view = this->cipher ? this->cipher->Open(part, data, isNewKey) : MakeView(this->file, data);
        return view;
    }

    [[nodiscard]] NExtent ReadExtent(NByteParser& header) const
    {
        NExtent extent;
        extent.offset = header.ReadLe32() * this->unit;
        extent.size = header.ReadLe32() * this->unit;
        return extent;
    }

    void AddPart(const QString& name, const NExtent& data)
    {
        if(data.size > 0)
        {
            NGamePack::AddStored(*this->reader, this->file, name, data);
        }
    }

    // It says where the parts of the code belong.
    void AddExtendedHeader(quint64 start)
    {
        constexpr quint64 EXTENDED_SIZE = 0x800;
        constexpr quint8 IS_CODE_PACKED = 1;
        const QByteArray data = OpenPart(N3dsCipher::NPart::EXTENDED_HEADER, { start, EXTENDED_SIZE }, false)->ReadBlock(0, EXTENDED_SIZE);
        NByteParser parser(data);
        this->notes += QStringLiteral("Title: %1\n").arg(QString::fromLatin1(NGamePack::ReadName(parser, 8)));
        parser.Seek(0x0D);
        this->isCodePacked = (parser.ReadU8() & IS_CODE_PACKED) != 0;
        parser.Seek(0x10);
        for(const char* const name : { "code", "read-only data", "data" })
        {
            const quint32 address = parser.ReadLe32();
            const quint32 pages = parser.ReadLe32();
            const quint32 size = parser.ReadLe32();
            parser.Skip(4);
            this->notes += QStringLiteral("code.bin, %1: address 0x%2, %3 pages, %4 bytes\n").arg(QLatin1StringView(name)).arg(address, 8, 16, QLatin1Char('0')).arg(pages).arg(size);
        }
        NGamePack::AddText(*this->reader, QStringLiteral("extended-header.bin"), data);
    }

    // The code, the icon, and the banner (ExeFS)
    void AddPrograms(const NExtent& programs)
    {
        constexpr quint64 HEADER_SIZE = 0x200;
        constexpr int MAX_COUNT = 10;
        constexpr quint64 MAX_ICON_SIZE = 1024 * 1024;
        const NFileReaderPtr oldView = OpenPart(N3dsCipher::NPart::PROGRAMS, programs, false);
        NByteParser header(oldView->ReadBlock(0, HEADER_SIZE));
        for(int index = 0; index < MAX_COUNT; index++)
        {
            const QByteArray name = NGamePack::ReadName(header, 8);
            const quint64 offset = header.ReadLe32();
            const quint64 size = header.ReadLe32();
            if(name.isEmpty())
            {
                continue;
            }
            const NExtent data{ HEADER_SIZE + offset, size };
            const bool isNewKey = name != "icon" && name != "banner";
            const NFileReaderPtr view = isNewKey ? OpenPart(N3dsCipher::NPart::PROGRAMS, programs, true) : oldView;
            if(name == ".code" && this->isCodePacked)
            {
                AddCode(view, data);
                continue;
            }
            const QString path = NProgramFile::CleanName(NGamePack::CleanPath(name.startsWith('.') ? name.sliced(1) : name)) + QStringLiteral(".bin");
            NGamePack::AddStored(*this->reader, view, path, data);
            if(name == "icon" && size <= MAX_ICON_SIZE)
            {
                AddIcon(*this->reader, view->ReadBlock(data.offset, size), QString());
            }
        }
    }

    void AddCode(const NFileReaderPtr& view, const NExtent& data)
    {
        const quint64 footerSize = NNintendoBlock::FOOTER_SIZE;
        if(data.size < footerSize)
        {
            ThrowDamaged();
        }
        const QByteArray footer = view->ReadBlock(data.offset + data.size - footerSize, footerSize);
        const std::optional<size_t> size = NNintendoBlock::GetBackwardSize({ reinterpret_cast<const quint8*>(footer.constData()), static_cast<size_t>(footer.size()) }, static_cast<size_t>(data.size));
        if(!size)
        {
            NGamePack::AddStored(*this->reader, view, QStringLiteral("code.bin"), data);
            return;
        }
        NGamePack::AddMade(*this->reader, QStringLiteral("code.bin"), static_cast<qint64>(*size), [view, data]
                           {
                               const QByteArray packed = view->ReadBlock(data.offset, data.size);
                               const std::vector<quint8> code = NNintendoBlock::UnpackBackward({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) });
                               return QByteArray(reinterpret_cast<const char*>(code.data()), static_cast<qsizetype>(code.size()));
                           });
    }

    // The files come behind the hashes of the hashes.
    void AddFiles(const NFileReaderPtr& view)
    {
        constexpr quint64 HEADER_SIZE = 0x60;
        constexpr quint32 MAX_BLOCK_BITS = 30;
        NByteParser header(view->ReadBlock(0, HEADER_SIZE));
        if(header.ReadBytes(4) != "IVFC")
        {
            ThrowDamaged();
        }
        header.Skip(4);
        const quint64 hashSize = header.ReadLe32();
        header.Seek(0x44);
        const quint64 size = header.ReadLe64();
        const quint32 blockBits = header.ReadLe32();
        if(blockBits > MAX_BLOCK_BITS)
        {
            ThrowDamaged();
        }
        const quint64 start = Align(HEADER_SIZE + hashSize, 1ULL << blockBits);
        NRomTree(*this->reader, MakeView(view, { start, std::min(size, view->GetSize() - std::min(start, view->GetSize())) })).Read(QStringLiteral("romfs/"));
    }

    NFileReaderPtr file;
    std::optional<N3dsCipher> cipher; // for encrypted programs
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    quint64 unit = MEDIA_UNIT;
    bool isCodePacked = false;
    QString notes;
};

struct NContent
{
    QString name;
    NExtent data;
    NFileReaderPtr plain; // what is inside, for an encrypted content
};

// Several contents become folders.
[[nodiscard]] NArchiveReaderPtr OpenContents(const NFileReaderPtr& file, const std::vector<NContent>& contents)
{
    if(contents.empty())
    {
        ThrowDamaged();
    }
    auto result = std::make_unique<NNestedReader>();
    for(const NContent& content : contents)
    {
        const QString prefix = contents.size() > 1 ? content.name + QLatin1Char('/') : QString();
        const NFileReaderPtr view = content.plain ? content.plain : MakeView(file, content.data);
        NArchiveReaderPtr reader;
        if(view->Peek(MAGIC_START, 4) == "NCCH" || contents.size() == 1)
        {
            reader = NContentParser(view).Parse();
        }
        else
        {
            auto plain = std::make_unique<NPackedReader>();
            NGamePack::AddStored(*plain, view, QStringLiteral("content.bin"), { 0, view->GetSize() });
            reader = std::move(plain);
        }
        result->Add(std::move(reader), [prefix](const QString& path)
                    {
                        const QString newPath = prefix + path;
                        return newPath;
                    });
    }
    return result;
}

[[nodiscard]] NArchiveReaderPtr OpenCartridge(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 0x200;
    constexpr quint64 PARTITIONS_START = 0x120;
    constexpr int MAX_UNIT_SHIFT = 16;
    static constexpr std::array NAMES{ "game", "manual", "download-play", "partition-3", "partition-4", "partition-5", "update-new-3ds", "update" };
    const QByteArray data = file->ReadBlock(0, HEADER_SIZE);
    NByteParser header(data);
    header.Seek(0x18E);
    const int unitShift = header.ReadU8();
    if(unitShift > MAX_UNIT_SHIFT)
    {
        ThrowDamaged();
    }
    header.Seek(PARTITIONS_START);
    std::vector<NContent> contents;
    for(const char* const name : NAMES)
    {
        NContent content;
        content.name = QLatin1StringView(name);
        content.data.offset = header.ReadLe32() * (MEDIA_UNIT << unitShift);
        content.data.size = header.ReadLe32() * (MEDIA_UNIT << unitShift);
        // Cut dumps can lack the update for the console.
        if(content.data.size > 0 && content.data.offset < file->GetSize())
        {
            content.data.size = std::min(content.data.size, file->GetSize() - content.data.offset);
            contents.push_back(std::move(content));
        }
    }
    NArchiveReaderPtr reader = OpenContents(file, contents);
    return reader;
}

// By the kind: RSA with 4096 or 2048 bits, or elliptic curves
[[nodiscard]] quint64 GetSignatureSize(quint32 kind)
{
    constexpr quint32 FIRST_SIGNATURE = 0x10003;
    constexpr std::array<quint64, 3> SIGNATURE_SIZES{ 0x240, 0x140, 0x80 };
    if(kind < FIRST_SIGNATURE || kind - FIRST_SIGNATURE >= SIGNATURE_SIZES.size())
    {
        ThrowDamaged();
    }
    return SIGNATURE_SIZES[kind - FIRST_SIGNATURE];
}

// A download: certificates, a ticket, a list of the contents (TMD), and the contents
[[nodiscard]] NArchiveReaderPtr OpenDownload(const NFileReaderPtr& file)
{
    constexpr quint64 ALIGNMENT = 64;
    constexpr quint64 MAX_LIST_SIZE = 16ULL * 1024 * 1024;
    constexpr quint64 COUNT_START = 0x9E;
    constexpr quint64 CONTENTS_START = 0x9C4;
    constexpr quint64 HASH_SIZE = 32;
    constexpr quint16 IS_ENCRYPTED = 1;
    NByteParser header(file->ReadBlock(0, CIA_HEADER_SIZE));
    header.Skip(8);
    const quint64 certificateSize = header.ReadLe32();
    const quint64 ticketSize = header.ReadLe32();
    const quint64 listSize = header.ReadLe32();
    header.Skip(12);
    const QByteArray isIncluded = header.ReadBytes(header.GetLeft());
    const quint64 ticketStart = Align(CIA_HEADER_SIZE, ALIGNMENT) + Align(certificateSize, ALIGNMENT);
    const quint64 listStart = ticketStart + Align(ticketSize, ALIGNMENT);
    if(listSize > MAX_LIST_SIZE || ticketSize > MAX_LIST_SIZE)
    {
        ThrowDamaged();
    }
    NByteParser list(file->ReadBlock(listStart, listSize));
    const quint64 infoStart = GetSignatureSize(list.ReadBe32());
    list.Seek(infoStart + COUNT_START);
    const quint16 count = list.ReadBe16();
    list.Seek(infoStart + CONTENTS_START);
    quint64 position = listStart + Align(listSize, ALIGNMENT);
    std::vector<NContent> contents;
    QByteArray titleKey;
    for(quint16 index = 0; index < count; index++)
    {
        list.Skip(4);
        const quint16 number = list.ReadBe16();
        const quint16 flags = list.ReadBe16();
        const quint64 size = list.ReadBe64();
        list.Skip(HASH_SIZE);
        const qsizetype byte = number / 8;
        if(byte < isIncluded.size() && !(static_cast<quint8>(isIncluded.at(byte)) >> (7 - number % 8) & 1))
        {
            continue;
        }
        NContent content{ QStringLiteral("content-%1").arg(number, 4, 10, QLatin1Char('0')), { position, size }, nullptr };
        if(flags & IS_ENCRYPTED)
        {
            if(titleKey.isEmpty())
            {
                const QByteArray ticket = file->ReadBlock(ticketStart, ticketSize);
                titleKey = N3dsCipher::GetTitleKey(*file, ticket.sliced(std::min<qsizetype>(ticket.size(), static_cast<qsizetype>(GetSignatureSize(NByteParser(ticket).ReadBe32())))));
            }
            content.plain = N3dsCipher::OpenContent(file, content.data, titleKey, number);
            if(contents.empty() && content.plain->Peek(MAGIC_START, 4) != "NCCH")
            {
                ThrowWrongKey(QStringLiteral("3ds/common"));
            }
        }
        contents.push_back(std::move(content));
        position = Align(position + size, ALIGNMENT);
    }
    NArchiveReaderPtr reader = OpenContents(file, contents);
    return reader;
}

[[nodiscard]] NArchiveReaderPtr OpenHomebrew(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_ICON_SIZE = 1024 * 1024;
    constexpr quint16 HEADER_SIZE = 0x20;
    constexpr quint16 EXTENDED_SIZE = 0x2C; // with an icon and files
    auto reader = std::make_unique<NPackedReader>();
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(4);
    const quint16 headerSize = header.ReadLe16();
    NGamePack::AddStored(*reader, file, QStringLiteral("header.bin"), { 0, headerSize });
    quint64 codeEnd = file->GetSize();
    if(headerSize >= EXTENDED_SIZE)
    {
        NByteParser extended(file->ReadBlock(HEADER_SIZE, EXTENDED_SIZE - HEADER_SIZE));
        const quint64 iconStart = extended.ReadLe32();
        const quint64 iconSize = extended.ReadLe32();
        const quint64 filesStart = extended.ReadLe32();
        if(iconSize > 0 && iconSize <= MAX_ICON_SIZE)
        {
            NGamePack::AddStored(*reader, file, QStringLiteral("icon.bin"), { iconStart, iconSize });
            AddIcon(*reader, file->ReadBlock(iconStart, iconSize), QString());
            codeEnd = iconStart;
        }
        if(filesStart > 0)
        {
            codeEnd = std::min(codeEnd, filesStart);
            NRomTree(*reader, MakeView(file, { filesStart, file->GetSize() - std::min(filesStart, file->GetSize()) })).Read(QStringLiteral("romfs/"));
        }
    }
    if(codeEnd < headerSize)
    {
        ThrowDamaged();
    }
    NGamePack::AddStored(*reader, file, QStringLiteral("code.bin"), { headerSize, codeEnd - headerSize });
    return reader;
}

[[nodiscard]] bool IsDownload(const NFileReader& file)
{
    // The size of the header, and the kind and version, which are zero
    const bool isMatch = file.Peek(0, 8) == QByteArrayLiteral("\x20\x20\0\0\0\0\0\0");
    return isMatch;
}

}

QStringList N3dsFormat::GetSuffixes() const
{
    return { QStringLiteral("3ds"), QStringLiteral("cci"), QStringLiteral("cia"), QStringLiteral("cxi"), QStringLiteral("cfa"), QStringLiteral("3dsx") };
}

bool N3dsFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(MAGIC_START, 4);
    return magic == "NCSD" || magic == "NCCH" || file.Peek(0, 4) == "3DSX" || IsDownload(file);
}

NArchiveReaderPtr N3dsFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader;
    if(file->Peek(0, 4) == "3DSX")
    {
        reader = OpenHomebrew(file);
    }
    else if(IsDownload(*file))
    {
        reader = OpenDownload(file);
    }
    else if(file->Peek(MAGIC_START, 4) == "NCSD")
    {
        reader = OpenCartridge(file);
    }
    else
    {
        reader = NContentParser(file).Parse();
    }
    return reader;
}

}
