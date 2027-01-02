#include "NPstFormat.h"

#include "NArchiveError.h"
#include "NGamePack.h"
#include "NMailBuilder.h"
#include "NMemorySource.h"
#include "NOutlookItem.h"
#include "NPstItem.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

using NPstFilePtr = std::shared_ptr<const NPstFile>;

// A name without slashes
QString MakeName(QString name, const QString& other)
{
    constexpr qsizetype MAX_LENGTH = 120;
    name = name.simplified().left(MAX_LENGTH).trimmed();
    name.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QLatin1Char('\\'), QLatin1Char('_'));
    return name.isEmpty() ? other : name;
}

NOutlookItem MakeItem(const NPstItem& values)
{
    return NOutlookItem([&values](quint16 number, quint16 type)
                        {
                            const QByteArray value = values.Read(number, type);
                            return value;
                        });
}

// Reads one mail with the mails that are attached to it.
class NPstMail final
{
public:
    explicit NPstMail(const NPstFile& file)
        : file(file)
    {
    }

    [[nodiscard]] QByteArray Make(const NPstFile::NNode& node, int depth = 0)
    {
        constexpr int MAX_DEPTH = 16;
        constexpr int MAX_ITEMS = 100'000;
        this->itemCount++;
        if(depth > MAX_DEPTH || this->itemCount > MAX_ITEMS)
        {
            ThrowDamaged();
        }
        const NPstItem values(this->file, node);
        const NOutlookItem item = MakeItem(values);
        NMailBuilder::NMail mail;
        mail.headers = item.GetHeaders();
        mail.text = item.GetText(NOutlookItem::TEXT);
        mail.page = item.GetPage();
        mail.rtf = mail.page.isEmpty() ? item.GetRtf() : QByteArray(); // both have the same text
        for(const auto& [id, inner] : values.GetInnerNodes().asKeyValueRange())
        {
            if(NPstFile::GetKind(id) == NPstFile::ATTACHMENT)
            {
                mail.files.push_back(MakeFile(inner, depth));
            }
        }
        const QByteArray data = NMailBuilder::Build(mail);
        AddSize(data);
        return data;
    }

private:
    [[nodiscard]] NMailBuilder::NFile MakeFile(const NPstFile::NNode& node, int depth)
    {
        const NPstItem values(this->file, node);
        NMailBuilder::NFile result;
        result.name = MakeName(MakeItem(values).GetFileName(), QStringLiteral("attachment"));
        const auto object = values.FindObject(NOutlookItem::ATTACHED_DATA);
        if(!object)
        {
            result.data = values.Read(NOutlookItem::ATTACHED_DATA, NOutlookItem::BINARY);
        }
        else if(NPstFile::GetKind(object->first) == NPstFile::MESSAGE)
        {
            result.data = Make(object->second, depth + 1);
            result.isMail = true;
        }
        else
        {
            result.data = this->file.ReadData(object->second); // a document of another program
        }
        AddSize(result.data);
        return result;
    }

    void AddSize(const QByteArray& data)
    {
        constexpr quint64 MAX_SIZE = 4096ULL * 1024 * 1024;
        this->size += static_cast<quint64>(data.size());
        if(this->size > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }

    const NPstFile& file;
    int itemCount = 0;
    quint64 size = 0;
};

class NPstLister final
{
public:
    explicit NPstLister(const NFileReaderPtr& archive)
        : file(std::make_shared<const NPstFile>(archive))
    {
    }

    [[nodiscard]] NArchiveReaderPtr List()
    {
        const NPstFile::NNodes& nodes = this->file->GetNodes();
        for(const auto& [id, node] : nodes.asKeyValueRange())
        {
            if(NPstFile::GetKind(id) == NPstFile::FOLDER && id != ROOT)
            {
                NArchiveEntry entry;
                entry.path = GetFolder(id, 0);
                entry.isDirectory = true;
                this->reader->AddEntry(std::move(entry));
            }
            else if(NPstFile::GetKind(id) == NPstFile::MESSAGE)
            {
                AddMail(node);
            }
        }
        return std::move(this->reader);
    }

private:
    static constexpr quint32 ROOT = 0x122;

    [[nodiscard]] QString GetFolder(quint32 id, int depth)
    {
        constexpr int MAX_DEPTH = 64;
        const auto known = this->folders.constFind(id);
        const auto node = this->file->GetNodes().constFind(id);
        QString path;
        if(known != this->folders.constEnd())
        {
            path = *known;
        }
        else if(id != ROOT && depth < MAX_DEPTH && node != this->file->GetNodes().constEnd() && NPstFile::GetKind(id) == NPstFile::FOLDER)
        {
            const QString parent = GetFolder(node->parent, depth + 1);
            QString name;
            try
            {
                const NPstItem values(*this->file, *node);
                name = MakeItem(values).GetText(NOutlookItem::DISPLAY_NAME);
            }
            catch(const NArchiveError& error)
            {
                this->reader->SetListError(error); // its mails can still be read
            }
            path = this->paths.Make((parent.isEmpty() ? QString() : parent + QLatin1Char('/')) + NGamePack::CleanPath(MakeName(name, QStringLiteral("folder"))));
            this->folders.insert(id, path);
        }
        return path;
    }

    void AddMail(const NPstFile::NNode& node)
    {
        NArchiveEntry entry;
        QString subject;
        try
        {
            const NPstItem values(*this->file, node);
            const NOutlookItem item = MakeItem(values);
            subject = item.GetText(NOutlookItem::SUBJECT);
            entry.modified = item.GetTime();
        }
        catch(const NArchiveError&)
        {
            // The mail is listed, and extracting it shows the error.
        }
        const QString folder = GetFolder(node.parent, 0);
        entry.path = this->paths.Make((folder.isEmpty() ? QString() : folder + QLatin1Char('/')) + NGamePack::CleanPath(MakeName(subject, QStringLiteral("mail")) + QStringLiteral(".eml")));
        entry.size = NArchiveEntry::UNKNOWN_SIZE;
        this->reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [file = this->file, node]
                              {
                                  NSourcePtr source = std::make_unique<NMemorySource>(NPstMail(*file).Make(node));
                                  return source;
                              });
    }

    NPstFilePtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NUniquePaths paths;
    QHash<quint32, QString> folders;
};

}

QStringList NPstFormat::GetSuffixes() const
{
    return { QStringLiteral("pst"), QStringLiteral("ost") };
}

bool NPstFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NPstFile::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NPstFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NPstLister(file).List();
    return reader;
}

}
