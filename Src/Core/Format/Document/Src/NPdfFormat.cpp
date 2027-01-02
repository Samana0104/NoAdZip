#include "NPdfFormat.h"

#include <QSet>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NPdfImage.h"
#include "NPdfText.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 64; // of groups of pages, and of forms in forms
constexpr qint64 UNKNOWN_SIZE = NArchiveEntry::UNKNOWN_SIZE;

struct NPage
{
    NPdfValue map;
    NPdfValue resources;
};

class NPdfReader final
{
public:
    explicit NPdfReader(NPdfFilePtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Open()
    {
        const NPdfValue root = this->file->Get(this->file->GetTrailer(), "Root");
        CollectPages(root.Get("Pages"), {}, 0);
        AddText();
        AddNotes(root);
        AddPictures();
        AddOthers();
        return std::move(this->reader);
    }

private:
    void CollectPages(const NPdfValue& link, const NPdfValue& resources, const int depth)
    {
        constexpr size_t MAX_PAGES = 1'000'000;
        if(depth > MAX_DEPTH || this->pages.size() > MAX_PAGES || (link.GetObject() != 0 && this->seen.contains(link.GetObject())))
        {
            return;
        }
        this->seen.insert(link.GetObject());
        const NPdfValue node = this->file->Resolve(link);
        const NPdfValue own = this->file->Get(node, "Resources");
        const NPdfValue& used = own.GetKind() == NPdfKind::MAP ? own : resources;
        const NPdfValue children = this->file->Get(node, "Kids");
        if(children.GetKind() != NPdfKind::LIST && node.GetKind() == NPdfKind::MAP)
        {
            this->pages.push_back({ node, used });
        }
        for(const NPdfValue& child : children.GetItems())
        {
            CollectPages(child, used, depth + 1);
        }
    }

    void AddText()
    {
        const bool hasFonts = std::ranges::any_of(this->pages, [this](const NPage& page)
                                                  {
                                                      return HasFonts(page.resources, 0) || HasNotes(page.map);
                                                  });
        if(!hasFonts)
        {
            return;
        }
        NGamePack::AddMade(*this->reader, this->paths.Make(QStringLiteral("text.txt")), UNKNOWN_SIZE, [file = this->file, pages = this->pages]
                           {
                               NPdfText text(file);
                               QString all(QChar::ByteOrderMark);
                               for(const NPage& page : pages)
                               {
                                   all += text.Read(page.map, page.resources);
                                   all += QStringLiteral("\n\n");
                               }
                               all.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
                               return all.toUtf8();
                           });
    }

    [[nodiscard]] bool HasFonts(const NPdfValue& resources, const int depth) const
    {
        constexpr int MAX_LEVEL = 4;
        const NPdfValue fonts = this->file->Get(resources, "Font");
        bool hasFonts = !fonts.GetItems().empty();
        const NPdfValue objects = this->file->Get(resources, "XObject");
        const std::span<const NPdfValue> items = objects.GetItems();
        for(size_t index = 1; index < items.size() && !hasFonts && depth < MAX_LEVEL; index += 2)
        {
            const NPdfValue form = this->file->Resolve(items[index]);
            hasFonts = form.Get("Subtype").IsName("Form") && HasFonts(this->file->Get(form, "Resources"), depth + 1);
        }
        return hasFonts;
    }

    // Notes and fields that are drawn on the page
    [[nodiscard]] bool HasNotes(const NPdfValue& page) const
    {
        const NPdfValue notes = this->file->Get(page, "Annots");
        const bool hasNotes = std::ranges::any_of(notes.GetItems(), [this](const NPdfValue& item)
                                                  {
                                                      const NPdfValue note = this->file->Resolve(item);
                                                      const NPdfObject form = this->file->Follow(this->file->Get(note, "AP").Get("N"));
                                                      return HasFonts(this->file->Get(form.value, "Resources"), 0);
                                                  });
        return hasNotes;
    }

    // The title and the like
    void AddNotes(const NPdfValue& root)
    {
        const NPdfValue info = this->file->Get(this->file->GetTrailer(), "Info");
        const std::span<const NPdfValue> items = info.GetItems();
        QString text;
        for(size_t index = 0; index + 1 < items.size(); index += 2)
        {
            const NPdfValue value = this->file->Resolve(items[index + 1]);
            const QString words = value.GetKind() == NPdfKind::TEXT ? NPdfFile::DecodeText(value.GetBytes()) : QString::fromLatin1(value.GetBytes());
            if(!words.trimmed().isEmpty())
            {
                text += QString::fromUtf8(items[index].GetBytes()) + QStringLiteral(": ") + words + QLatin1Char('\n');
            }
        }
        NDocumentFiles::AddText(*this->reader, this->paths.Make(QStringLiteral("info.txt")), text);
        AddStream(this->file->Follow(root.Get("Metadata")), QStringLiteral("metadata.xml"));
    }

    void AddStream(const NPdfObject& object, const QString& path, const qint64 size = UNKNOWN_SIZE)
    {
        if(object.HasStream())
        {
            NGamePack::AddMade(*this->reader, this->paths.Make(path), size, [file = this->file, object]
                               {
                                   const QByteArray unpacked = file->UnpackAll(object);
                                   return unpacked;
                               });
        }
    }

    void AddPictures()
    {
        const int digits = static_cast<int>(QString::number(this->pages.size()).size());
        for(size_t page = 0; page < this->pages.size(); page++)
        {
            int count = 0;
            QSet<quint32> forms;
            AddPagePictures(this->pages[page].resources, QStringLiteral("images/page%1").arg(page + 1, digits, 10, QLatin1Char('0')), count, forms, 0);
        }
    }

    void AddPagePictures(const NPdfValue& resources, const QString& prefix, int& count, QSet<quint32>& forms, const int depth)
    {
        const NPdfValue objects = this->file->Get(resources, "XObject");
        const std::span<const NPdfValue> items = objects.GetItems();
        for(size_t index = 1; index < items.size() && depth < MAX_DEPTH; index += 2)
        {
            const quint32 number = items[index].GetObject();
            const NPdfValue object = this->file->Resolve(items[index]);
            const bool isForm = object.Get("Subtype").IsName("Form");
            if(isForm && !forms.contains(number))
            {
                forms.insert(number);
                AddPagePictures(this->file->Get(object, "Resources"), prefix, count, forms, depth + 1);
            }
            else if(!isForm && object.Get("Subtype").IsName("Image") && number != 0 && !this->pictures.contains(number))
            {
                count++;
                AddPicture(number, resources, prefix + QStringLiteral("-%1").arg(count));
            }
        }
    }

    void AddPicture(const quint32 number, const NPdfValue& resources, const QString& path)
    {
        this->pictures.insert(number);
        const std::shared_ptr<const NPdfImage> image = std::make_shared<const NPdfImage>(this->file, number, resources);
        NGamePack::AddMade(*this->reader, this->paths.Make(path + QLatin1Char('.') + image->GetSuffix()), image->GetSize(), [image]
                           {
                               const QByteArray made = image->Make();
                               return made;
                           });
        const quint32 mask = image->GetMask();
        const NPdfValue soft = this->file->Read(number).value.Get("SMask");
        this->pictures.insert(soft.GetObject());
        this->pictures.insert(this->file->Read(number).value.Get("Mask").GetObject());
        if(mask != 0)
        {
            const std::shared_ptr<const NPdfImage> maskImage = std::make_shared<const NPdfImage>(this->file, mask, resources);
            NGamePack::AddMade(*this->reader, this->paths.Make(path + QStringLiteral("-mask.") + maskImage->GetSuffix()), maskImage->GetSize(), [maskImage]
                               {
                                   const QByteArray made = maskImage->Make();
                                   return made;
                               });
        }
    }

    // Fonts, attached files, and pictures that no page uses
    void AddOthers()
    {
        int count = 0;
        for(const quint32 number : this->file->GetNumbers())
        {
            const NPdfObject object = this->file->Read(number);
            const NPdfValue& map = object.value;
            if(map.GetKind() != NPdfKind::MAP)
            {
                continue;
            }
            if(object.HasStream() && map.Get("Subtype").IsName("Image") && !this->pictures.contains(number))
            {
                count++;
                AddPicture(number, {}, QStringLiteral("images/other-%1").arg(count));
            }
            else if(map.Get("FontName").GetKind() != NPdfKind::NOTHING)
            {
                AddFont(map);
            }
            else if(map.Get("EF").GetKind() != NPdfKind::NOTHING)
            {
                AddAttachment(map);
            }
        }
    }

    void AddAttachment(const NPdfValue& map)
    {
        const NPdfValue files = this->file->Get(map, "EF");
        NPdfObject attached;
        for(const char* const key : { "UF", "F", "Unix", "DOS", "Mac" })
        {
            attached = attached.HasStream() ? attached : this->file->Follow(files.Get(key));
        }
        QString name;
        for(const char* const key : { "UF", "F", "Unix", "DOS", "Mac" })
        {
            name = name.isEmpty() ? NPdfFile::DecodeText(this->file->Get(map, key).GetBytes()) : name;
        }
        if(attached.HasStream() && !this->files.contains(attached.number))
        {
            this->files.insert(attached.number);
            name = name.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
            AddStream(attached, NGamePack::CleanPath(QStringLiteral("attachments/") + (name.isEmpty() ? QString::number(attached.number) : name)));
        }
    }

    void AddFont(const NPdfValue& map)
    {
        QString suffix = QStringLiteral("ttf");
        NPdfObject font = this->file->Follow(map.Get("FontFile2"));
        if(!font.HasStream())
        {
            font = this->file->Follow(map.Get("FontFile3"));
            suffix = this->file->Get(font.value, "Subtype").IsName("OpenType") ? QStringLiteral("otf") : QStringLiteral("cff");
        }
        const bool isOld = !font.HasStream();
        if(isOld)
        {
            font = this->file->Follow(map.Get("FontFile"));
            suffix = QStringLiteral("pfb");
        }
        if(!font.HasStream() || this->files.contains(font.number))
        {
            return;
        }
        this->files.insert(font.number);
        const QString name = NNameDecoder::Decode(this->file->Get(map, "FontName").GetBytes());
        const QString path = NGamePack::CleanPath(QStringLiteral("fonts/") + (name.isEmpty() ? QString::number(font.number) : QString(name).replace(QLatin1Char('/'), QLatin1Char('_')))) + QLatin1Char('.') + suffix;
        if(isOld)
        {
            NGamePack::AddMade(*this->reader, this->paths.Make(path), UNKNOWN_SIZE, [file = this->file, font]
                               {
                                   const QByteArray made = MakeOldFont(*file, font);
                                   return made;
                               });
        }
        else
        {
            AddStream(font, path);
        }
    }

    // Programs expect a head in front of each of the three parts.
    [[nodiscard]] static QByteArray MakeOldFont(const NPdfFile& file, const NPdfObject& font)
    {
        constexpr quint8 MARK = 128;
        constexpr quint8 TEXT_PART = 1;
        constexpr quint8 BINARY_PART = 2;
        constexpr quint8 END_PART = 3;
        const QByteArray data = file.UnpackAll(font);
        if(data.startsWith(static_cast<char>(MARK)))
        {
            return data;
        }
        NByteBuilder all;
        qsizetype pos = 0;
        quint8 kind = TEXT_PART;
        for(const char* const name : { "Length1", "Length2", "Length3" })
        {
            const qsizetype left = data.size() - pos;
            const qsizetype size = kind == TEXT_PART && pos > 0 ? left : std::clamp<qsizetype>(file.Get(font.value, name).GetInteger(), 0, left);
            if(size > 0)
            {
                all.AddU8(MARK);
                all.AddU8(kind);
                all.AddLe(static_cast<quint32>(size));
                all.AddBytes(data.mid(pos, size));
            }
            kind = kind == TEXT_PART ? BINARY_PART : TEXT_PART;
            pos += size;
        }
        all.AddU8(MARK);
        all.AddU8(END_PART);
        return { reinterpret_cast<const char*>(all.GetBytes().data()), static_cast<qsizetype>(all.GetBytes().size()) };
    }

    NPdfFilePtr file;
    std::vector<NPage> pages;
    QSet<quint32> seen;     // groups of pages
    QSet<quint32> pictures; // that are in the list, or are masks of others
    QSet<quint32> files;
    NUniquePaths paths;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NPdfFormat::GetSuffixes() const
{
    return { QStringLiteral("pdf") };
}

bool NPdfFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MAX_START = 1024;
    const QByteArray head = file.Peek(0, MAX_START);
    return head.contains("%PDF-");
}

NArchiveReaderPtr NPdfFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NPdfReader(std::make_shared<const NPdfFile>(*file)).Open();
    return reader;
}

}
