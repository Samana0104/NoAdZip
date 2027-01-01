#include "NGameCubeWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackTree.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView HEADER{ "discHeader" };
constexpr QLatin1StringView SETTINGS{ "discSettings" };
constexpr QLatin1StringView LOADER{ "loader" };
constexpr QLatin1StringView PROGRAM{ "program" };

struct NDiscFile
{
    NPackItem item;
    quint64 offset = 0;
};

// The list of all files: folders say where they end, and the names follow behind.
class NFileList final
{
public:
    explicit NFileList(const NPackNode& root)
    {
        constexpr quint32 IS_FOLDER = 0x01000000;
        this->items.push_back({ IS_FOLDER, 0, 0, nullptr });
        AddFolder(root);
        this->items.front().size = static_cast<quint32>(this->items.size());
    }

    // start: where the first file can be. Returns where the last one ends.
    quint64 PlaceFiles(quint64 start)
    {
        for(NItem& item : this->items)
        {
            if(item.node && !item.node->IsDirectory())
            {
                // The console plays music from the disc in whole blocks.
                constexpr quint64 ALIGNMENT = 32;
                constexpr quint64 MUSIC_ALIGNMENT = 32 * 1024;
                const bool isMusic = item.node->name.endsWith(QLatin1StringView(".adp"), Qt::CaseInsensitive) || item.node->name.endsWith(QLatin1StringView(".dtk"), Qt::CaseInsensitive);
                const quint64 alignment = isMusic ? MUSIC_ALIGNMENT : ALIGNMENT;
                start = (start + alignment - 1) / alignment * alignment;
                item.place = NPackField::Fit<quint32>(start);
                start += item.node->item->size;
            }
        }
        return start;
    }

    [[nodiscard]] std::vector<quint8> Make() const
    {
        NByteBuilder bytes;
        for(const NItem& item : this->items)
        {
            bytes.AddBe(item.name);
            bytes.AddBe(item.place);
            bytes.AddBe(item.size);
        }
        bytes.AddBytes(this->names.GetBytes());
        return bytes.GetBytes();
    }

    [[nodiscard]] std::vector<NDiscFile> GetFiles() const
    {
        std::vector<NDiscFile> files;
        for(const NItem& item : this->items)
        {
            if(item.node && !item.node->IsDirectory())
            {
                files.push_back({ *item.node->item, item.place });
            }
        }
        return files;
    }

private:
    struct NItem
    {
        quint32 name;
        quint32 place; // of folders: the number of the folder around it
        quint32 size;  // of folders: the number of the first item behind it
        const NPackNode* node;
    };

    void AddFolder(const NPackNode& folder)
    {
        constexpr quint32 IS_FOLDER = 0x01000000;
        const quint32 number = static_cast<quint32>(this->items.size() - 1);
        std::vector<NPackNode*> children = folder.children;
        std::ranges::sort(children, {}, [](const NPackNode* node)
                          {
                              return node->name.toUtf8().toUpper();
                          });
        for(const NPackNode* const node : children)
        {
            if(node->item->IsLink() || this->names.GetBytes().size() >= IS_FOLDER)
            {
                ThrowUnsupported(node->item->path);
            }
            const quint32 name = static_cast<quint32>(this->names.GetBytes().size());
            this->names.AddBytes(node->name.toUtf8());
            this->names.AddU8(0);
            const size_t index = this->items.size();
            if(!node->IsDirectory())
            {
                this->items.push_back({ name, 0, NPackField::Fit<quint32>(node->item->size), node });
                continue;
            }
            this->items.push_back({ name | IS_FOLDER, number, 0, node });
            AddFolder(*node);
            this->items[index].size = static_cast<quint32>(this->items.size());
        }
    }

    std::vector<NItem> items;
    NByteBuilder names;
};

// The files of the game, without the folder that our reader puts them in
[[nodiscard]] QList<NPackItem> GetGameFiles(const NPackJob& job)
{
    QList<NPackItem> files;
    for(NPackItem item : job.items)
    {
        constexpr QLatin1StringView FOLDER{ "files/" };
        const bool isOld = item.path == QLatin1StringView("sys/fst.bin") || item.path == QLatin1StringView("sys") || item.path == FOLDER.chopped(1);
        if(item.slot != NPackSlot::MAIN || isOld)
        {
            continue; // The list of the files is made again.
        }
        item.path = item.path.startsWith(FOLDER) ? item.path.sliced(FOLDER.size()) : item.path;
        files.push_back(item);
    }
    return files;
}

}

QStringList NGameCubeWriter::GetSuffixes() const
{
    return { QStringLiteral("gcm") };
}

QList<NPackSlot> NGameCubeWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { HEADER, NSlotKind::ONE_FILE, { QStringLiteral("sys/boot.bin"), QStringLiteral("/boot.bin") }, true, {}, {} },
        { SETTINGS, NSlotKind::ONE_FILE, { QStringLiteral("sys/bi2.bin"), QStringLiteral("/bi2.bin") }, false, {}, {} },
        { LOADER, NSlotKind::ONE_FILE, { QStringLiteral("sys/apploader.img"), QStringLiteral("/apploader.img") }, true, {}, {} },
        { PROGRAM, NSlotKind::ONE_FILE, { QStringLiteral("sys/main.dol"), QStringLiteral("/*.dol") }, true, {}, {} },
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
    };
}

bool NGameCubeWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NGameCubeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    MakeLayout(job, input).Write(input, out);
}

NPackLayout NGameCubeWriter::MakeLayout(const NPackJob& job, const NPackInput& input)
{
    constexpr qsizetype HEADER_SIZE = 0x440;
    constexpr qsizetype PLACES_START = 0x420;
    constexpr quint64 SETTINGS_SIZE = 0x2000;
    constexpr quint64 PROGRAM_ALIGNMENT = 0x100;
    const NPackItem& loader = job.GetFile(LOADER);
    const NPackItem& program = job.GetFile(PROGRAM);
    const NPackItem* const settings = job.FindFile(SETTINGS);
    const QByteArray oldHeader = input.Read(job.GetFile(HEADER), HEADER_SIZE);
    if(oldHeader.size() != HEADER_SIZE || (settings && settings->size != SETTINGS_SIZE))
    {
        ThrowUnsupported(job.GetFile(HEADER).path);
    }
    const QList<NPackItem> gameFiles = GetGameFiles(job);
    const NPackTree tree(gameFiles);
    NFileList list(tree.GetRoot());
    const quint64 listSize = list.Make().size();

    NPackLayout content;
    if(settings)
    {
        content.AddFile(*settings);
    }
    else
    {
        content.AddZeros(SETTINGS_SIZE);
    }
    content.AddFile(loader);
    const auto align = [&content](quint64 alignment)
    {
        content.AddZeros((0 - (HEADER_SIZE + content.GetSize())) % alignment);
        return HEADER_SIZE + content.GetSize();
    };
    const quint64 programStart = align(PROGRAM_ALIGNMENT);
    content.AddFile(program);
    const quint64 listStart = align(PROGRAM_ALIGNMENT);
    const quint64 end = list.PlaceFiles(listStart + listSize);
    content.AddData(list.Make());
    for(const NDiscFile& file : list.GetFiles())
    {
        content.AddZeros(file.offset - HEADER_SIZE - content.GetSize());
        content.AddFile(file.item);
    }
    constexpr quint64 MAX_SIZE = 1'459'978'240; // of a real disc
    if(end > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder header;
    header.AddBytes(oldHeader.first(PLACES_START));
    header.AddBe(NPackField::Fit<quint32>(programStart));
    header.AddBe(NPackField::Fit<quint32>(listStart));
    header.AddBe(NPackField::Fit<quint32>(listSize));
    header.AddBe(NPackField::Fit<quint32>(listSize)); // the largest one of all discs of the game
    header.AddBytes(oldHeader.sliced(static_cast<qsizetype>(header.GetBytes().size())));
    NPackLayout disc;
    disc.AddData(header.GetBytes());
    disc.AddLayout(content);
    return disc;
}

}
