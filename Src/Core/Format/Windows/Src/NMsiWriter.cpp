#include "NMsiWriter.h"

#include <QRegularExpression>
#include <QUuid>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCabWriter.h"
#include "NCompoundBuilder.h"
#include "NMsiDatabase.h"
#include "NPackTree.h"
#include "NShortNames.h"
#include "NTimeEncoder.h"
#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

using namespace Qt::StringLiterals;
using NKind = NMsiDatabase::NKind;
using NRow = NMsiDatabase::NRow;

constexpr QLatin1StringView TITLE{ "title" };
constexpr QLatin1StringView VERSION{ "version" };
constexpr QLatin1StringView AUTHOR{ "author" };
constexpr QLatin1StringView FEATURE{ "Complete" };
constexpr QLatin1StringView TOP_FOLDER{ "INSTALLFOLDER" };
constexpr int LANGUAGE = 1033; // of the messages that Windows does not translate by itself
constexpr int NAME_SIZE = 72;
const QString NO_TEXT;

// The same text always gives the same number, so that Windows knows the program when it is installed again.
[[nodiscard]] QString MakeId(const QString& text)
{
    const QUuid space(u"{5C0C1E0B-8D2C-4C5B-9F0E-6B7A3D1F2A90}"_s);
    const QString id = QUuid::createUuidV5(space, text).toString().toUpper();
    return id;
}

// What Windows shows and checks before it opens the database
[[nodiscard]] QByteArray MakeSummary(const QString& title, const QString& author)
{
    constexpr quint32 KIND_SHORT = 2;
    constexpr quint32 KIND_LONG = 3;
    constexpr quint32 KIND_TEXT = 30;
    constexpr quint32 KIND_TIME = 64;
    constexpr qint16 CODE_PAGE_UTF8 = static_cast<qint16>(65001);
    constexpr quint32 WINDOWS_INSTALLER = 500; // the oldest version that can install for one user
    constexpr quint32 IS_PACKED = 2;
    constexpr quint32 READ_ONLY = 2;
    constexpr quint32 HEADER_SIZE = 48;
    std::map<quint32, QByteArray> values;
    const auto addText = [&values](quint32 key, const QString& text)
    {
        NByteBuilder value;
        const QByteArray bytes = text.toUtf8() + '\0';
        value.AddLe(KIND_TEXT);
        value.AddLe(static_cast<quint32>(bytes.size()));
        value.AddBytes(bytes);
        value.Pad(sizeof(quint32));
        values[key] = QByteArray(reinterpret_cast<const char*>(value.GetBytes().data()), static_cast<qsizetype>(value.GetBytes().size()));
    };
    const auto addNumber = [&values](quint32 key, quint32 kind, auto number)
    {
        NByteBuilder value;
        value.AddLe(kind);
        value.AddLe(number);
        value.Pad(sizeof(quint32));
        values[key] = QByteArray(reinterpret_cast<const char*>(value.GetBytes().data()), static_cast<qsizetype>(value.GetBytes().size()));
    };
    const quint64 now = NTimeEncoder::ToFileTime(QDateTime::currentDateTimeUtc());
    addNumber(1, KIND_SHORT, static_cast<quint16>(CODE_PAGE_UTF8));
    addText(2, u"Installation Database"_s);
    addText(3, title);
    addText(4, author);
    addText(5, u"Installer"_s);
    addText(7, u"x64;%1"_s.arg(LANGUAGE));
    addText(9, QUuid::createUuid().toString().toUpper()); // Every file needs another one.
    addNumber(12, KIND_TIME, now);
    addNumber(13, KIND_TIME, now);
    addNumber(14, KIND_LONG, WINDOWS_INSTALLER);
    addNumber(15, KIND_LONG, IS_PACKED);
    addText(18, u"NoAdZip"_s);
    addNumber(19, KIND_LONG, READ_ONLY);

    NByteBuilder places;
    NByteBuilder data;
    const quint32 dataStart = static_cast<quint32>((values.size() + 1) * 2 * sizeof(quint32));
    for(const auto& [key, value] : values)
    {
        places.AddLe(key);
        places.AddLe(static_cast<quint32>(dataStart + data.GetBytes().size()));
        data.AddBytes(value);
    }
    NByteBuilder out;
    out.AddLe(quint16{ 0xFFFE }); // the order of the bytes
    out.AddLe(quint16{ 0 });
    out.AddLe(quint32{ 0x00020006 }); // the version of Windows
    out.AddBytes(QByteArray(16, '\0'));
    out.AddLe(quint32{ 1 });
    out.AddBytes(QByteArray::fromHex("e0859ff2f94f6810ab9108002b27b3d9"));
    out.AddLe(HEADER_SIZE);
    out.AddLe(static_cast<quint32>(dataStart + data.GetBytes().size()));
    out.AddLe(static_cast<quint32>(values.size()));
    out.AddBytes(places.GetBytes());
    out.AddBytes(data.GetBytes());
    return QByteArray(reinterpret_cast<const char*>(out.GetBytes().data()), static_cast<qsizetype>(out.GetBytes().size()));
}

class NInstallerBuilder final
{
public:
    explicit NInstallerBuilder(const NPackJob& job)
        : job(job)
        , tree(job.items)
        , title(job.values.value(TITLE))
        , version(job.values.value(VERSION))
        , author(job.values.value(AUTHOR))
    {
        static const QRegularExpression VERSION_FORM(u"^[0-9]{1,3}\\.[0-9]{1,3}(\\.[0-9]{1,5})?$"_s);
        static const QRegularExpression FORBIDDEN(u"[\\\\/:*?\"<>|]"_s);
        if(!VERSION_FORM.match(this->version).hasMatch())
        {
            ThrowUnsupported(this->version);
        }
        this->folderName = QString(this->title).replace(FORBIDDEN, u"_"_s);
        this->author = this->author.isEmpty() ? this->title : this->author;
    }

    void Write(const NPackInput& input, NFileWriter& out)
    {
        constexpr quint64 MAX_INNER_SIZE = 512ULL * 1024 * 1024; // larger ones would need too much memory
        AddFolder(this->tree.GetRoot(), TOP_FOLDER, {});
        const quint64 totalSize = std::accumulate(this->cabFiles.begin(), this->cabFiles.end(), quint64{ 0 }, [](quint64 sum, const NPackItem& item)
                                                  {
                                                      return sum + item.size;
                                                  });
        const bool isInside = totalSize <= MAX_INNER_SIZE;
        QList<NPackItem> streams;
        QString cabinet;
        if(!this->cabFiles.isEmpty() && isInside)
        {
            NVectorSink sink;
            const std::vector<quint8> start = NCabWriter::WriteFiles(this->cabFiles, input, this->job.level, sink);
            std::ranges::copy(start, sink.GetBytes().begin());
            const QString name = u"files.cab"_s;
            streams.push_back(NPackItem::Make(NMsiDatabase::EncodeName(name, false), QByteArray(reinterpret_cast<const char*>(sink.GetBytes().data()), static_cast<qsizetype>(sink.GetBytes().size()))));
            cabinet = u'#' + name;
        }
        else if(!this->cabFiles.isEmpty())
        {
            NFileWriter& neighbor = out.AddNeighbor(u"cab"_s);
            neighbor.WriteAt(0, NCabWriter::WriteFiles(this->cabFiles, input, this->job.level, neighbor));
            cabinet = neighbor.GetPath().section(u'/', -1);
        }
        AddTables(cabinet);
        streams << this->database.MakeStreams();
        streams.push_back(NPackItem::Make(u"[5]SummaryInformation"_s, MakeSummary(this->title, this->author)));
        const NPackTree streamTree(streams);
        constexpr NCompoundBuilder::NClassId INSTALLER{ 0x84, 0x10, 0x0C, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
        NCompoundBuilder(streamTree, INSTALLER, input).Write(out);
    }

private:
    [[nodiscard]] static QString GetName(NShortNames& names, const QString& name)
    {
        const QString shortName = QString::fromLatin1(names.AddText(name));
        return shortName == name ? name : shortName + u'|' + name;
    }

    // Each file is a component, the smallest part that Windows installs and counts.
    void AddComponent(const QString& id, const QString& path, const QString& folder, const QString& file)
    {
        constexpr int IS_64_BIT = 256;
        this->components.push_back({ id, MakeId(this->title + u'\n' + this->author + u'\n' + path), folder, IS_64_BIT, NO_TEXT, file });
        this->featureParts.push_back({ FEATURE, id });
    }

    void AddFolder(const NPackNode& folder, const QString& id, const QString& path)
    {
        constexpr int IS_PACKED = 0;
        NShortNames names;
        if(folder.children.empty() && folder.parent)
        {
            const QString component = u"E%1"_s.arg(folder.index);
            AddComponent(component, path, id, NO_TEXT);
            this->emptyFolders.push_back({ id, component });
        }
        for(const NPackNode* const node : folder.children)
        {
            const QString name = GetName(names, node->name);
            const QString childPath = path + u'/' + node->name;
            if(node->item->IsLink() || node->name.contains(u'|'))
            {
                ThrowUnsupported(node->item->path);
            }
            if(node->IsDirectory())
            {
                const QString child = u"D%1"_s.arg(node->index);
                this->folders.push_back({ child, id, name });
                AddFolder(*node, child, childPath);
                continue;
            }
            if(node->item->size > static_cast<quint64>(std::numeric_limits<int>::max()) || this->cabFiles.size() >= std::numeric_limits<qint16>::max())
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            const QString file = u"F%1"_s.arg(node->index);
            const QString component = u"C%1"_s.arg(node->index);
            AddComponent(component, childPath, id, file);
            NPackItem item = *node->item;
            item.path = file;
            this->cabFiles.push_back(item);
            this->files.push_back({ file, component, name, static_cast<int>(item.size), NO_TEXT, NO_TEXT, IS_PACKED, static_cast<int>(this->cabFiles.size()) });
        }
    }

    void AddTables(const QString& cabinet)
    {
        constexpr int ID_SIZE = 38;
        constexpr int TEXT_SIZE = 255;
        const QString older = u"OLDERVERSION"_s;
        const QString upgradeId = MakeId(this->title + u'\n' + this->author);
        // Both together mean that it is installed for one user.
        this->database.AddTable(u"Property"_s, { { u"Property"_s, NKind::TEXT, NAME_SIZE, true }, { u"Value"_s, NKind::LOCAL_TEXT } },
                                {
                                    { u"ProductCode"_s, MakeId(this->title + u'\n' + this->author + u'\n' + this->version) },
                                    { u"ProductName"_s, this->title },
                                    { u"ProductVersion"_s, this->version },
                                    { u"ProductLanguage"_s, QString::number(LANGUAGE) },
                                    { u"Manufacturer"_s, this->author },
                                    { u"UpgradeCode"_s, upgradeId },
                                    { u"ALLUSERS"_s, u"2"_s },
                                    { u"MSIINSTALLPERUSER"_s, u"1"_s },
                                    { u"ARPNOMODIFY"_s, u"1"_s },
                                    { u"SecureCustomProperties"_s, older },
                                });
        NShortNames names;
        this->folders.push_back({ u"TARGETDIR"_s, NO_TEXT, u"SourceDir"_s });
        this->folders.push_back({ u"ProgramFiles64Folder"_s, u"TARGETDIR"_s, u"."_s });
        this->folders.push_back({ TOP_FOLDER, u"ProgramFiles64Folder"_s, GetName(names, this->folderName) });
        this->database.AddTable(u"Directory"_s, { { u"Directory"_s, NKind::TEXT, NAME_SIZE, true }, { u"Directory_Parent"_s, NKind::TEXT, NAME_SIZE, false, true }, { u"DefaultDir"_s, NKind::LOCAL_TEXT, TEXT_SIZE } }, this->folders);
        this->database.AddTable(u"Component"_s, { { u"Component"_s, NKind::TEXT, NAME_SIZE, true }, { u"ComponentId"_s, NKind::TEXT, ID_SIZE, false, true }, { u"Directory_"_s, NKind::TEXT, NAME_SIZE }, { u"Attributes"_s, NKind::SHORT }, { u"Condition"_s, NKind::TEXT, TEXT_SIZE, false, true }, { u"KeyPath"_s, NKind::TEXT, NAME_SIZE, false, true } }, this->components);
        this->database.AddTable(u"File"_s, { { u"File"_s, NKind::TEXT, NAME_SIZE, true }, { u"Component_"_s, NKind::TEXT, NAME_SIZE }, { u"FileName"_s, NKind::LOCAL_TEXT, TEXT_SIZE }, { u"FileSize"_s, NKind::LONG }, { u"Version"_s, NKind::TEXT, NAME_SIZE, false, true }, { u"Language"_s, NKind::TEXT, 20, false, true }, { u"Attributes"_s, NKind::SHORT, 0, false, true }, { u"Sequence"_s, NKind::SHORT } }, this->files);
        this->database.AddTable(u"Feature"_s, { { u"Feature"_s, NKind::TEXT, ID_SIZE, true }, { u"Feature_Parent"_s, NKind::TEXT, ID_SIZE, false, true }, { u"Title"_s, NKind::LOCAL_TEXT, 64, false, true }, { u"Description"_s, NKind::LOCAL_TEXT, TEXT_SIZE, false, true }, { u"Display"_s, NKind::SHORT, 0, false, true }, { u"Level"_s, NKind::SHORT }, { u"Directory_"_s, NKind::TEXT, NAME_SIZE, false, true }, { u"Attributes"_s, NKind::SHORT } },
                                { { FEATURE, NO_TEXT, this->title, NO_TEXT, 1, 1, TOP_FOLDER, 0 } });
        this->database.AddTable(u"FeatureComponents"_s, { { u"Feature_"_s, NKind::TEXT, ID_SIZE, true }, { u"Component_"_s, NKind::TEXT, NAME_SIZE, true } }, this->featureParts);
        this->database.AddTable(u"CreateFolder"_s, { { u"Directory_"_s, NKind::TEXT, NAME_SIZE, true }, { u"Component_"_s, NKind::TEXT, NAME_SIZE, true } }, this->emptyFolders);
        const std::vector<NRow> media{ { 1, static_cast<int>(this->cabFiles.size()), NO_TEXT, cabinet, NO_TEXT, NO_TEXT } };
        this->database.AddTable(u"Media"_s, { { u"DiskId"_s, NKind::SHORT, 0, true }, { u"LastSequence"_s, NKind::SHORT }, { u"DiskPrompt"_s, NKind::LOCAL_TEXT, 64, false, true }, { u"Cabinet"_s, NKind::TEXT, TEXT_SIZE, false, true }, { u"VolumeLabel"_s, NKind::TEXT, 32, false, true }, { u"Source"_s, NKind::TEXT, NAME_SIZE, false, true } }, media);
        // Removes an older version that is there already.
        this->database.AddTable(u"Upgrade"_s, { { u"UpgradeCode"_s, NKind::TEXT, ID_SIZE, true }, { u"VersionMin"_s, NKind::TEXT, 20, true, true }, { u"VersionMax"_s, NKind::TEXT, 20, true, true }, { u"Language"_s, NKind::TEXT, TEXT_SIZE, true, true }, { u"Attributes"_s, NKind::LONG, 0, true }, { u"Remove"_s, NKind::TEXT, TEXT_SIZE, false, true }, { u"ActionProperty"_s, NKind::TEXT, NAME_SIZE } },
                                { { upgradeId, NO_TEXT, this->version, NO_TEXT, 0, NO_TEXT, older } });

        AddSteps(u"InstallExecuteSequence"_s, { { "FindRelatedProducts", 25 }, { "CostInitialize", 800 }, { "FileCost", 900 }, { "CostFinalize", 1000 }, { "InstallValidate", 1400 }, { "RemoveExistingProducts", 1450 }, { "InstallInitialize", 1500 }, { "ProcessComponents", 1600 }, { "UnpublishFeatures", 1800 }, { "RemoveFiles", 3500 }, { "RemoveFolders", 3600 }, { "CreateFolders", 3700 }, { "InstallFiles", 4000 }, { "RegisterUser", 6000 }, { "RegisterProduct", 6100 }, { "PublishFeatures", 6300 }, { "PublishProduct", 6400 }, { "InstallFinalize", 6600 } });
        AddSteps(u"InstallUISequence"_s, { { "FindRelatedProducts", 25 }, { "CostInitialize", 800 }, { "FileCost", 900 }, { "CostFinalize", 1000 }, { "ExecuteAction", 1300 } });
        AddSteps(u"AdminExecuteSequence"_s, { { "CostInitialize", 800 }, { "FileCost", 900 }, { "CostFinalize", 1000 }, { "InstallValidate", 1400 }, { "InstallInitialize", 1500 }, { "InstallAdminPackage", 3900 }, { "InstallFiles", 4000 }, { "InstallFinalize", 6600 } });
        AddSteps(u"AdminUISequence"_s, { { "CostInitialize", 800 }, { "FileCost", 900 }, { "CostFinalize", 1000 }, { "ExecuteAction", 1300 } });
        AddSteps(u"AdvtExecuteSequence"_s, { { "CostInitialize", 800 }, { "CostFinalize", 1000 }, { "InstallValidate", 1400 }, { "InstallInitialize", 1500 }, { "PublishFeatures", 6300 }, { "PublishProduct", 6400 }, { "InstallFinalize", 6600 } });
    }

    void AddSteps(const QString& table, const std::vector<std::pair<const char*, int>>& steps)
    {
        std::vector<NRow> rows;
        for(const auto& [action, number] : steps)
        {
            rows.push_back({ QString::fromLatin1(action), NO_TEXT, number });
        }
        this->database.AddTable(table, { { u"Action"_s, NKind::TEXT, NAME_SIZE, true }, { u"Condition"_s, NKind::TEXT, 255, false, true }, { u"Sequence"_s, NKind::SHORT, 0, false, true } }, rows);
    }

    const NPackJob& job;
    NPackTree tree;
    QString title;
    QString version;
    QString author;
    QString folderName;
    NMsiDatabase database;
    std::vector<NRow> folders;
    std::vector<NRow> emptyFolders;
    std::vector<NRow> components;
    std::vector<NRow> featureParts;
    std::vector<NRow> files;
    QList<NPackItem> cabFiles; // in the order of the table
};

}

QStringList NMsiWriter::GetSuffixes() const
{
    return { u"msi"_s };
}

QList<NPackSlot> NMsiWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { TITLE, NSlotKind::ONE_TEXT, {}, true, {}, {} },
        { VERSION, NSlotKind::ONE_TEXT, {}, true, {}, u"1.0.0"_s },
        { AUTHOR, NSlotKind::ONE_TEXT, {}, false, {}, {} },
    };
}

bool NMsiWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMsiWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NInstallerBuilder(job).Write(input, out);
}

}
