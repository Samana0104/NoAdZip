#include "NMobiFormat.h"

#include <QFileInfo>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NMobiBook.h"
#include "NPalmDocBlock.h"

namespace NoAdZip
{

namespace
{

// What a record with a resource holds. Kindle puts a header before most kinds.
struct NResource
{
    QString suffix;
    quint64 start = 0;
    bool isFont = false;
};

std::optional<NResource> FindResource(const QByteArray& head)
{
    constexpr quint64 SIZE_POS = 4;
    std::optional<NResource> resource;
    if(head.startsWith("\xFF\xD8"))
    {
        resource = { QStringLiteral("jpg") };
    }
    else if(head.startsWith("GIF8"))
    {
        resource = { QStringLiteral("gif") };
    }
    else if(head.startsWith("\x89PNG"))
    {
        resource = { QStringLiteral("png") };
    }
    else if(head.startsWith("BM"))
    {
        resource = { QStringLiteral("bmp") };
    }
    else if(head.startsWith("%MOP") || head.startsWith("%PDF"))
    {
        resource = { QStringLiteral("pdf") };
    }
    else if(head.startsWith("FONT"))
    {
        resource = { QStringLiteral("ttf"), 0, true };
    }
    else if((head.startsWith("VIDE") || head.startsWith("AUDI") || head.startsWith("CRES")) && head.size() >= 8)
    {
        const quint32 start = qFromBigEndian<quint32>(head.constData() + SIZE_POS);
        resource = { head.startsWith("VIDE") ? QStringLiteral("mp4") : head.startsWith("AUDI") ? QStringLiteral("mp3")
                                                                                               : QStringLiteral("jpg"),
                     start };
    }
    return resource;
}

// Fonts are packed, and their start is mixed with a key.
QByteArray ReadFont(const QByteArray& record)
{
    constexpr quint64 HEADER_START = 4;
    constexpr quint32 IS_PACKED = 1;
    constexpr quint32 IS_MIXED = 2;
    constexpr qsizetype MIXED_SIZE = 1040;
    NByteParser parser(record);
    parser.Skip(HEADER_START);
    const quint32 size = parser.ReadBe32();
    const quint32 flags = parser.ReadBe32();
    const quint32 start = parser.ReadBe32();
    const quint32 keySize = parser.ReadBe32();
    const quint32 keyPos = parser.ReadBe32();
    parser.Seek(keyPos);
    const QByteArray key = parser.ReadBytes(keySize);
    parser.Seek(start);
    QByteArray font = parser.ReadBytes(parser.GetLeft());
    if((flags & IS_MIXED) != 0 && !key.isEmpty())
    {
        for(qsizetype index = 0; index < std::min(MIXED_SIZE, font.size()); index++)
        {
            font[index] = static_cast<char>(font[index] ^ key[index % key.size()]);
        }
    }
    if((flags & IS_PACKED) != 0)
    {
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(font));
        font = NGamePack::ReadAll(*source, size);
    }
    return font;
}

class NMobiParser final
{
public:
    explicit NMobiParser(const NFileReaderPtr& file)
        : file(file)
        , database(std::make_shared<NPalmDatabase>(file))
    {
    }

    NArchiveReaderPtr Parse()
    {
        const QByteArray kind = NPalmDatabase::GetKind(*this->file);
        if(kind == NPalmDatabase::BOOK)
        {
            ReadBook();
        }
        else if(kind == NPalmDatabase::TEXT)
        {
            ReadPalmText();
        }
        else if(kind == NPalmDatabase::PICTURES)
        {
            AddResources(0, this->database->GetRecords().size());
        }
        else
        {
            const QString folder = this->database->HasResources() ? QStringLiteral("resources/") : QStringLiteral("records/");
            for(const NPalmDatabase::NRecord& record : this->database->GetRecords())
            {
                NGamePack::AddStored(*this->reader, this->file, folder + NGamePack::CleanPath(record.name + ".bin"), record.data);
            }
        }
        return std::move(this->reader);
    }

private:
    void ReadBook()
    {
        NMobiBook book(*this->database, 0);
        const std::optional<size_t> newStart = book.GetNewStart();
        const std::vector<QString> pictures = AddResources(book.GetFirstPicture(), this->database->GetRecords().size());
        NDocumentFiles::AddText(*this->reader, QStringLiteral("info.txt"), book.GetInfo());
        if(newStart)
        {
            NMobiBook newBook(*this->database, *newStart);
            AddParts(newBook.MakeParts(pictures), QString());
            // The old form is the same book for old devices. Its pictures are one folder above.
            std::vector<QString> above = pictures;
            for(QString& path : above)
            {
                path = path.isEmpty() ? path : QStringLiteral("../") + path;
            }
            AddParts(book.MakeParts(above), QStringLiteral("old/"));
        }
        else
        {
            AddParts(book.MakeParts(pictures), QString());
        }
    }

    void AddParts(const std::vector<NMobiBook::NPart>& parts, const QString& folder)
    {
        for(const NMobiBook::NPart& part : parts)
        {
            NGamePack::AddText(*this->reader, folder + part.path, part.data);
        }
    }

    // Returns the names by their number, which starts with 1. Records without a resource count too.
    std::vector<QString> AddResources(const size_t first, const size_t end)
    {
        constexpr quint64 HEAD_SIZE = 16;
        const std::vector<NPalmDatabase::NRecord>& records = this->database->GetRecords();
        std::vector<QString> names(1);
        int largeCount = 0;
        for(size_t index = first; index < end; index++)
        {
            const NExtent& data = records[index].data;
            const QByteArray head = this->file->ReadBlock(data.offset, std::min(data.size, HEAD_SIZE));
            const std::optional<NResource> resource = FindResource(head);
            QString name;
            if(head.startsWith("SRCS") && data.size > HEAD_SIZE)
            {
                NGamePack::AddStored(*this->reader, this->file, QStringLiteral("source.zip"), { data.offset + HEAD_SIZE, data.size - HEAD_SIZE });
            }
            else if(head.startsWith("RESC"))
            {
                const QByteArray text = this->database->Read(index);
                const qsizetype start = text.indexOf('<');
                const qsizetype last = text.lastIndexOf('>');
                if(start >= 0 && last > start)
                {
                    NGamePack::AddText(*this->reader, QStringLiteral("metadata.xml"), text.sliced(start, last + 1 - start));
                }
            }
            else if(resource && resource->start <= data.size)
            {
                const bool isLarge = head.startsWith("CRES"); // a better form of a picture
                largeCount += isLarge ? 1 : 0;
                const QString folder = resource->isFont ? QStringLiteral("fonts/font") : isLarge ? QStringLiteral("images/large")
                                                                                                 : QStringLiteral("images/image");
                name = QStringLiteral("%1%2.%3").arg(folder).arg(isLarge ? largeCount : static_cast<int>(names.size()), 5, 10, QLatin1Char('0')).arg(resource->suffix);
                if(resource->isFont)
                {
                    NGamePack::AddMade(*this->reader, name, NArchiveEntry::UNKNOWN_SIZE, [database = this->database, index]
                                       {
                                           const QByteArray font = ReadFont(database->Read(index));
                                           return font;
                                       });
                }
                else
                {
                    NGamePack::AddStored(*this->reader, this->file, name, { data.offset + resource->start, data.size - resource->start });
                }
            }
            names.push_back(name);
        }
        return names;
    }

    // Books before Mobipocket: one text without pictures
    void ReadPalmText()
    {
        constexpr quint16 PLAIN = 1;
        constexpr quint16 PALM = 2;
        constexpr quint64 COUNT_POS = 8;
        constexpr qsizetype MAX_RECORD = 64 * 1024;
        NByteParser parser(this->database->Read(0));
        const quint16 method = parser.ReadBe16();
        parser.Seek(COUNT_POS);
        const quint16 count = parser.ReadBe16();
        parser.Skip(sizeof(quint16));
        const bool isLocked = parser.GetLeft() >= sizeof(quint16) && parser.ReadBe16() != 0;
        if(isLocked || (method != PLAIN && method != PALM))
        {
            ThrowUnsupported(isLocked ? QStringLiteral("Kindle DRM") : QStringLiteral("PalmDOC %1").arg(method));
        }
        QByteArray text;
        for(quint16 index = 1; index <= count; index++)
        {
            const QByteArray record = this->database->Read(index);
            text += method == PALM ? NPalmDocBlock::Unpack(record, MAX_RECORD) : record;
        }
        const QString name = QFileInfo(this->file->GetPath()).completeBaseName();
        const bool isPage = text.left(1024).toLower().contains("<html");
        NGamePack::AddText(*this->reader, name + (isPage ? QStringLiteral(".html") : QStringLiteral(".txt")), text);
    }

    NFileReaderPtr file;
    std::shared_ptr<const NPalmDatabase> database;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NMobiFormat::GetSuffixes() const
{
    return { QStringLiteral("mobi"), QStringLiteral("azw3"), QStringLiteral("azw"), QStringLiteral("prc"), QStringLiteral("pdb"), QStringLiteral("azw4"), QStringLiteral("res") };
}

bool NMobiFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray kind = NPalmDatabase::GetKind(file);
    bool isMatch = kind == NPalmDatabase::BOOK || kind == NPalmDatabase::TEXT || kind == NPalmDatabase::PICTURES;
    const QString suffix = QFileInfo(file.GetPath()).suffix().toLower();
    if(!isMatch && (suffix == QStringLiteral("pdb") || suffix == QStringLiteral("prc")))
    {
        isMatch = NPalmDatabase::IsValid(file); // .pdb has several meanings.
    }
    return isMatch;
}

NArchiveReaderPtr NMobiFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NMobiParser(file).Parse();
    return reader;
}

}
