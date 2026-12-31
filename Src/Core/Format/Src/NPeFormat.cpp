#include "NPeFormat.h"

#include <QSet>
#include <QtEndian>

#include "NByteParser.h"
#include "NMemorySource.h"
#include "NPackedReader.h"
#include "NPeParser.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_TEXT_SIZE = 64 * 1024 * 1024; // of the version or of all strings in one language
constexpr quint32 STRINGS_PER_BLOCK = 16;

using NResources = std::vector<NPeResource>;
using NImages = std::map<std::pair<quint32, quint32>, NResources>; // by type and number, in all languages

template <typename T>
    requires std::is_unsigned_v<T>
void AddLe(QByteArray& bytes, T value)
{
    const T little = qToLittleEndian(value);
    bytes.append(reinterpret_cast<const char*>(&little), sizeof(little));
}

QByteArray Read(const NFileReader& file, const NPeResource& resource)
{
    if(!resource.isStored)
    {
        ThrowUnsupported(QStringLiteral("EXE packer"));
    }
    const QByteArray data = file.ReadBlock(resource.data.offset, resource.data.size);
    return data;
}

// Icons and cursors are stored without the header that a file has, and each size is a resource of its own. This puts the file together.
QByteArray MakeIcon(const NFileReader& file, const NImages& allImages, const NPeResource& group)
{
    constexpr quint32 FILE_HEADER_SIZE = 6;
    constexpr quint32 FILE_ENTRY_SIZE = 16;
    constexpr quint32 HOTSPOT_SIZE = 4;
    const bool isCursor = group.Is(NPeType::CURSOR_GROUP);
    NByteParser table(Read(file, group));
    table.Skip(4);
    const quint16 count = table.ReadLe16();
    QByteArray header;
    AddLe<quint16>(header, 0);
    AddLe<quint16>(header, isCursor ? 2 : 1);
    AddLe<quint16>(header, count);
    QByteArray images;
    for(quint32 index = 0; index < count; index++)
    {
        QByteArray shape = table.ReadBytes(8); // size, colors, planes and bits
        table.Skip(4);
        const quint32 id = table.ReadLe16();
        const auto candidates = allImages.find({ static_cast<quint32>(isCursor ? NPeType::CURSOR : NPeType::ICON), id });
        if(candidates == allImages.end())
        {
            ThrowDamaged();
        }
        const auto sameLanguage = std::ranges::find(candidates->second, group.language, &NPeResource::language);
        const NPeResource& found = sameLanguage != candidates->second.end() ? *sameLanguage : candidates->second.front();
        QByteArray image = Read(file, found);
        if(isCursor)
        {
            // The group has 16 bit sizes, and the height counts twice. The image starts with the active point.
            NByteParser sizes(shape);
            const quint16 width = sizes.ReadLe16();
            const quint16 height = sizes.ReadLe16() / 2;
            shape.clear();
            shape += static_cast<char>(width);
            shape += static_cast<char>(height);
            AddLe<quint16>(shape, 0);
            shape += NByteParser(image).ReadBytes(HOTSPOT_SIZE);
            image.remove(0, HOTSPOT_SIZE);
        }
        header += shape;
        AddLe(header, static_cast<quint32>(image.size()));
        AddLe(header, static_cast<quint32>(FILE_HEADER_SIZE + count * FILE_ENTRY_SIZE + images.size()));
        images += image;
        if(static_cast<quint64>(images.size()) > file.GetSize())
        {
            ThrowDamaged(); // the same images again and again
        }
    }
    return header + images;
}

// Bitmaps are stored without the header of the file, which tells where the pixels are.
QByteArray MakeBitmap(const QByteArray& data)
{
    constexpr quint32 FILE_HEADER_SIZE = 14;
    constexpr quint32 OLD_HEADER_SIZE = 12;
    constexpr quint32 INFO_HEADER_SIZE = 40;
    constexpr quint32 MASKS = 3;
    constexpr quint32 MASKS_WITH_ALPHA = 6;
    constexpr quint32 MAX_PALETTE_BITS = 8;
    NByteParser info(data);
    const quint32 infoSize = info.ReadLe32();
    quint64 pixels = quint64{ FILE_HEADER_SIZE } + infoSize;
    if(infoSize == OLD_HEADER_SIZE)
    {
        info.Seek(10);
        const quint16 bits = info.ReadLe16();
        pixels += bits <= MAX_PALETTE_BITS ? (3U << bits) : 0;
    }
    else
    {
        info.Seek(14);
        const quint16 bits = info.ReadLe16();
        const quint32 compression = info.ReadLe32();
        info.Seek(32);
        const quint32 usedColors = info.ReadLe32();
        const quint64 colors = usedColors == 0 && bits <= MAX_PALETTE_BITS ? 1U << bits : usedColors;
        pixels += colors * sizeof(quint32);
        if(infoSize == INFO_HEADER_SIZE)
        {
            pixels += compression == MASKS ? 12 : compression == MASKS_WITH_ALPHA ? 16
                                                                                  : 0;
        }
    }
    QByteArray bitmap("BM");
    AddLe(bitmap, static_cast<quint32>(FILE_HEADER_SIZE + data.size()));
    AddLe<quint32>(bitmap, 0);
    AddLe(bitmap, static_cast<quint32>(pixels));
    return bitmap + data;
}

QString ReadUtf16(NByteParser& bytes, quint64 length)
{
    QString text;
    for(quint64 index = 0; index < length; index++)
    {
        text += QChar(bytes.ReadLe16());
    }
    return text;
}

// One line for each string: number, tab, text
QByteArray MakeStrings(const NFileReader& file, const NResources& blocks)
{
    QString lines = QChar(QChar::ByteOrderMark);
    for(const NPeResource& block : blocks)
    {
        NByteParser strings(Read(file, block));
        for(quint32 index = 0; index < STRINGS_PER_BLOCK && strings.GetLeft() >= sizeof(quint16); index++)
        {
            const quint16 length = strings.ReadLe16();
            QString text = ReadUtf16(strings, length);
            if(length > 0)
            {
                const qint64 id = (qint64{ block.name.id } - 1) * STRINGS_PER_BLOCK + index;
                text.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('\r'), QStringLiteral("\\r"));
                text.replace(QLatin1Char('\n'), QStringLiteral("\\n")).replace(QLatin1Char('\t'), QStringLiteral("\\t"));
                lines += QStringLiteral("%1\t%2\r\n").arg(QString::number(id), text);
            }
        }
    }
    const QByteArray utf8 = lines.toUtf8();
    return utf8;
}

// The version is a tree of blocks: length, length of the value, kind, name, value, inner blocks. Only texts such as "ProductName" are written.
void AddVersion(const QByteArray& block, int depth, QString& lines)
{
    constexpr int TEXT_DEPTH = 3; // root, StringFileInfo, language, text
    constexpr quint64 HEADER_SIZE = 6;
    NByteParser bytes(block);
    const quint64 end = std::min<quint64>(bytes.ReadLe16(), static_cast<quint64>(block.size()));
    const quint64 valueLength = bytes.ReadLe16();
    const bool isText = bytes.ReadLe16() != 0;
    QString name;
    while(true)
    {
        const char16_t letter = bytes.ReadLe16();
        if(letter == 0)
        {
            break;
        }
        name += QChar(letter);
    }
    const auto align = [](quint64 position)
    {
        return (position + 3) & ~quint64{ 3 };
    };
    quint64 position = align(bytes.GetPos());
    if(depth == TEXT_DEPTH)
    {
        // Some compilers count bytes instead of letters.
        const quint64 length = position < end ? std::min(valueLength, (end - position) / sizeof(char16_t)) : 0;
        if(isText && length > 0)
        {
            bytes.Seek(position);
            const QString value = ReadUtf16(bytes, length);
            lines += name + QStringLiteral(": ") + value.section(QChar::Null, 0, 0) + QStringLiteral("\r\n");
        }
        return;
    }
    if(depth == 1 && name != QLatin1StringView("StringFileInfo"))
    {
        return;
    }
    position = align(position + valueLength * (isText ? sizeof(char16_t) : 1));
    while(position + HEADER_SIZE <= end)
    {
        const QByteArray inner = block.sliced(static_cast<qsizetype>(position), static_cast<qsizetype>(end - position));
        const quint16 innerSize = NByteParser(inner).ReadLe16();
        if(innerSize < HEADER_SIZE)
        {
            break;
        }
        AddVersion(inner, depth + 1, lines);
        position = align(position + innerSize);
    }
}

QByteArray MakeVersion(const QByteArray& data)
{
    QString lines = QChar(QChar::ByteOrderMark);
    AddVersion(data, 0, lines);
    const QByteArray utf8 = lines.toUtf8();
    return utf8;
}

QString GetFolder(const NPeName& type)
{
    struct NKnown
    {
        quint32 id;
        QLatin1StringView folder;
    };
    static constexpr std::array KNOWN{
        NKnown{ 1, QLatin1StringView("cursor") },
        NKnown{ 2, QLatin1StringView("bitmap") },
        NKnown{ 3, QLatin1StringView("icon") },
        NKnown{ 4, QLatin1StringView("menu") },
        NKnown{ 5, QLatin1StringView("dialog") },
        NKnown{ 6, QLatin1StringView("string") },
        NKnown{ 7, QLatin1StringView("fontdir") },
        NKnown{ 8, QLatin1StringView("font") },
        NKnown{ 9, QLatin1StringView("accelerator") },
        NKnown{ 10, QLatin1StringView("rcdata") },
        NKnown{ 11, QLatin1StringView("messagetable") },
        NKnown{ 12, QLatin1StringView("cursor") },
        NKnown{ 14, QLatin1StringView("icon") },
        NKnown{ 16, QLatin1StringView("version") },
        NKnown{ 21, QLatin1StringView("anicursor") },
        NKnown{ 22, QLatin1StringView("aniicon") },
        NKnown{ 23, QLatin1StringView("html") },
        NKnown{ 24, QLatin1StringView("manifest") },
    };
    if(!type.text.isEmpty())
    {
        return type.text;
    }
    const auto known = std::ranges::find(KNOWN, type.id, &NKnown::id);
    const QString folder = known != KNOWN.end() ? QString(known->folder) : QStringLiteral("type-%1").arg(type.id);
    return folder;
}

class NPeReader final
{
public:
    explicit NPeReader(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    NArchiveReaderPtr Open()
    {
        const NPeParser parser(*this->file);
        try
        {
            AddResources(parser.FindResources());
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
            this->reader->SetListError(error); // the sections can still be fine
        }
        for(const NPeSection& section : parser.GetSections())
        {
            if(section.data.size > 0)
            {
                NProgramFile::AddPart(*this->reader, this->file, QStringLiteral("sections/") + NProgramFile::CleanName(section.name), section.data);
            }
        }
        const NExtent signature = parser.GetSignature();
        if(signature.size > 0)
        {
            NProgramFile::AddPart(*this->reader, this->file, QStringLiteral("signature.bin"), signature);
        }
        // The signature comes last, behind up to 7 bytes that fill the gap. Appended data ends where it starts.
        constexpr quint64 ALIGNMENT = 8;
        if(signature.size == 0)
        {
            NProgramFile::AddTail(*this->reader, this->file, parser.GetEnd());
        }
        else if(signature.offset - parser.GetEnd() >= ALIGNMENT)
        {
            const auto program = std::make_shared<NFileReader>(this->file, std::vector<NExtent>{ { 0, signature.offset } });
            NProgramFile::AddTail(*this->reader, program, parser.GetEnd());
        }
        return std::move(this->reader);
    }

private:
    void AddResources(const NResources& resources)
    {
        QSet<QString> keys;
        auto allImages = std::make_shared<NImages>();
        for(const NPeResource& resource : resources)
        {
            // Only names that exist in several languages need the language.
            const QString key = GetKey(resource);
            if(keys.contains(key))
            {
                this->translated.insert(key);
            }
            keys.insert(key);
            if(resource.Is(NPeType::ICON_GROUP) || resource.Is(NPeType::CURSOR_GROUP))
            {
                FindImages(resource);
            }
            else if((resource.Is(NPeType::ICON) || resource.Is(NPeType::CURSOR)) && resource.name.text.isEmpty())
            {
                (*allImages)[{ resource.type.id, resource.name.id }].push_back(resource);
            }
        }
        this->images = std::move(allImages);
        std::map<quint32, NResources> strings; // by language
        for(const NPeResource& resource : resources)
        {
            if(resource.Is(NPeType::STRING) && resource.isStored)
            {
                strings[resource.language].push_back(resource);
            }
            else
            {
                Add(resource);
            }
        }
        for(const auto& [language, blocks] : strings)
        {
            AddStrings(language, blocks);
        }
    }

    [[nodiscard]] static QString GetPath(const NPeResource& resource)
    {
        const QString name = resource.name.text.isEmpty() ? QString::number(resource.name.id) : resource.name.text;
        const QString path = QStringLiteral("resources/") + NProgramFile::CleanName(GetFolder(resource.type)) + QLatin1Char('/') + NProgramFile::CleanName(name);
        return path;
    }

    // Icons and groups of icons are different, although they get into the same folder.
    [[nodiscard]] static QString GetKey(const NPeResource& resource)
    {
        const QString key = QString::number(resource.type.id) + QLatin1Char('/') + GetPath(resource);
        return key;
    }

    // Notes the images that become a part of an icon file.
    void FindImages(const NPeResource& group)
    {
        constexpr quint64 HEADER_SIZE = 6;
        constexpr quint64 ENTRY_SIZE = 14;
        if(!group.isStored || group.data.size < HEADER_SIZE)
        {
            return;
        }
        NByteParser table(Read(*this->file, group));
        table.Seek(4);
        const quint16 count = table.ReadLe16();
        for(quint64 index = 0; index < count && HEADER_SIZE + (index + 1) * ENTRY_SIZE <= group.data.size; index++)
        {
            table.Seek(HEADER_SIZE + index * ENTRY_SIZE + ENTRY_SIZE - sizeof(quint16));
            (group.Is(NPeType::ICON_GROUP) ? this->usedIcons : this->usedCursors).insert(table.ReadLe16());
        }
    }

    void Add(const NPeResource& resource)
    {
        const bool isIcon = resource.Is(NPeType::ICON);
        const bool isUsed = resource.name.text.isEmpty() && ((isIcon && this->usedIcons.contains(resource.name.id)) || (resource.Is(NPeType::CURSOR) && this->usedCursors.contains(resource.name.id)));
        if(isUsed)
        {
            return;
        }
        if(!resource.isStored)
        {
            this->reader->SetListError(NArchiveError(NArchiveErrorKind::UNSUPPORTED, QStringLiteral("EXE packer")));
            return;
        }
        if(resource.Is(NPeType::ICON_GROUP) || resource.Is(NPeType::CURSOR_GROUP))
        {
            AddMade(resource, resource.Is(NPeType::ICON_GROUP) ? QStringLiteral("ico") : QStringLiteral("cur"), [file = this->file, allImages = this->images, resource]
                    {
                        const QByteArray icon = MakeIcon(*file, *allImages, resource);
                        return icon;
                    });
        }
        else if(resource.Is(NPeType::BITMAP))
        {
            AddMade(resource, QStringLiteral("bmp"), [file = this->file, resource]
                    {
                        const QByteArray bitmap = MakeBitmap(Read(*file, resource));
                        return bitmap;
                    });
        }
        else if(resource.Is(NPeType::VERSION) && resource.data.size <= MAX_TEXT_SIZE)
        {
            AddMade(resource, QStringLiteral("txt"), [file = this->file, resource]
                    {
                        const QByteArray version = MakeVersion(Read(*file, resource));
                        return version;
                    });
        }
        else
        {
            NProgramFile::AddPart(*this->reader, this->file, MakePath(resource, FindSuffix(resource)), resource.data);
        }
    }

    [[nodiscard]] QString FindSuffix(const NPeResource& resource) const
    {
        QString suffix = NProgramFile::GuessSuffix(*this->file, resource.data);
        if(suffix == QLatin1StringView("bin") && (resource.Is(NPeType::HTML) || resource.Is(NPeType::MANIFEST)))
        {
            suffix = resource.Is(NPeType::HTML) ? QStringLiteral("html") : QStringLiteral("xml");
        }
        return suffix;
    }

    [[nodiscard]] QString MakePath(const NPeResource& resource, const QString& suffix) const
    {
        QString path = GetPath(resource);
        // Names such as "LOGO.PNG" already have it.
        const QString ending = QLatin1Char('.') + suffix;
        const bool hasSuffix = path.endsWith(ending, Qt::CaseInsensitive);
        if(this->translated.contains(GetKey(resource)))
        {
            path.insert(hasSuffix ? path.size() - ending.size() : path.size(), QStringLiteral(".%1").arg(resource.language));
        }
        return hasSuffix ? path : path + ending;
    }

    void AddMade(const NPeResource& resource, const QString& suffix, std::function<QByteArray()> make)
    {
        AddMadeFile(MakePath(resource, suffix), std::move(make));
    }

    void AddMadeFile(const QString& path, std::function<QByteArray()> make)
    {
        NArchiveEntry entry;
        entry.path = path;
        entry.size = NArchiveEntry::UNKNOWN_SIZE;
        this->reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [make = std::move(make)]
                              {
                                  NSourcePtr source = std::make_unique<NMemorySource>(make());
                                  return source;
                              });
    }

    void AddStrings(quint32 language, const NResources& blocks)
    {
        quint64 size = 0;
        for(const NPeResource& block : blocks)
        {
            size += block.data.size;
        }
        if(size > MAX_TEXT_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        AddMadeFile(QStringLiteral("resources/string/%1.txt").arg(language), [file = this->file, blocks]
                    {
                        const QByteArray strings = MakeStrings(*file, blocks);
                        return strings;
                    });
    }

    NFileReaderPtr file;
    std::shared_ptr<const NImages> images;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    QSet<QString> translated;
    QSet<quint32> usedIcons;
    QSet<quint32> usedCursors;
};

}

QStringList NPeFormat::GetSuffixes() const
{
    return { QStringLiteral("exe"), QStringLiteral("dll"), QStringLiteral("sys"), QStringLiteral("ocx"), QStringLiteral("scr"), QStringLiteral("cpl"), QStringLiteral("mui") };
}

bool NPeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NPeParser(file).IsProgram();
    return isMatch;
}

NArchiveReaderPtr NPeFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NPeReader(file).Open();
    return reader;
}

}
