#include "NRomFsBuilder.h"

#include <QCryptographicHash>

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 NO_OFFSET = 0xFFFFFFFF;
constexpr quint64 BLOCK_SIZE = 4096; // that has a hash of its own
constexpr quint32 BLOCK_BITS = 12;

[[nodiscard]] QByteArray GetName(const NPackNode& node)
{
    NByteBuilder name;
    for(const QChar letter : node.name)
    {
        name.AddLe(quint16{ letter.unicode() });
    }
    return QByteArray(reinterpret_cast<const char*>(name.GetBytes().data()), static_cast<qsizetype>(name.GetBytes().size()));
}

// A table that finds an item by its folder and name. Items with the same place in it are linked.
class NHashTable final
{
public:
    explicit NHashTable(size_t itemCount)
        : buckets(GetBucketCount(itemCount), NO_OFFSET)
    {
    }

    // Returns the item that had the place before.
    [[nodiscard]] quint32 Add(quint32 parent, const QString& name, quint32 offset)
    {
        constexpr quint32 START = 123456789;
        constexpr int TURN = 5;
        quint32 hash = parent ^ START;
        for(const QChar letter : name)
        {
            hash = std::rotr(hash, TURN) ^ letter.unicode();
        }
        const quint32 previous = std::exchange(this->buckets[hash % this->buckets.size()], offset);
        return previous;
    }

    void Write(NByteBuilder& out) const
    {
        for(const quint32 bucket : this->buckets)
        {
            out.AddLe(bucket);
        }
    }

private:
    // The console expects the same number as the official tools use.
    [[nodiscard]] static size_t GetBucketCount(size_t itemCount)
    {
        constexpr size_t SMALLEST = 3;
        constexpr size_t SMALL = 19;
        constexpr std::array<size_t, 7> PRIMES{ 2, 3, 5, 7, 11, 13, 17 };
        size_t count = std::max(itemCount, SMALLEST);
        if(itemCount >= SMALLEST && itemCount < SMALL)
        {
            count |= 1;
        }
        const auto hasPrime = [&count](size_t prime)
        {
            return count % prime == 0;
        };
        while(itemCount >= SMALL && std::ranges::any_of(PRIMES, hasPrime))
        {
            count++;
        }
        return count;
    }

    std::vector<quint32> buckets;
};

class NTreeWriter final
{
public:
    explicit NTreeWriter(const QList<NPackItem>& items)
        : tree(items)
        , places(this->tree.GetNodes().size())
        , links(this->places.size())
    {
    }

    [[nodiscard]] NPackLayout Make()
    {
        constexpr quint32 HEADER_SIZE = 0x28;
        constexpr quint64 DATA_ALIGNMENT = 16;
        PlaceNodes();
        NHashTable folderTable(this->folders.size());
        NHashTable fileTable(this->files.size());
        NByteBuilder folderList;
        NByteBuilder fileList;
        NPackLayout data;
        for(const NPackNode* const folder : this->folders)
        {
            const quint32 parent = GetPlace(folder->parent ? folder->parent : folder);
            const NLinks& folderLinks = this->links[folder->index];
            folderList.AddLe(parent);
            folderList.AddLe(folderLinks.next);
            folderList.AddLe(folderLinks.firstFolder);
            folderList.AddLe(folderLinks.firstFile);
            folderList.AddLe(folderTable.Add(parent, folder->name, GetPlace(folder)));
            AddName(folderList, *folder);
        }
        for(const NPackNode* const file : this->files)
        {
            const quint32 parent = GetPlace(file->parent);
            data.Align(DATA_ALIGNMENT);
            fileList.AddLe(parent);
            fileList.AddLe(this->links[file->index].next);
            fileList.AddLe(data.GetSize());
            fileList.AddLe(file->item->size);
            fileList.AddLe(fileTable.Add(parent, file->name, GetPlace(file)));
            AddName(fileList, *file);
            data.AddFile(*file->item);
        }

        NByteBuilder tables;
        NByteBuilder header;
        header.AddLe(HEADER_SIZE);
        const auto add = [&](const auto& table)
        {
            NByteBuilder bytes;
            table.Write(bytes);
            header.AddLe(static_cast<quint32>(HEADER_SIZE + tables.GetBytes().size()));
            header.AddLe(static_cast<quint32>(bytes.GetBytes().size()));
            tables.AddBytes(bytes.GetBytes());
        };
        const auto addList = [&](const NByteBuilder& list)
        {
            header.AddLe(static_cast<quint32>(HEADER_SIZE + tables.GetBytes().size()));
            header.AddLe(NPackField::Fit<quint32>(list.GetBytes().size()));
            tables.AddBytes(list.GetBytes());
        };
        add(folderTable);
        addList(folderList);
        add(fileTable);
        addList(fileList);
        const quint64 dataStart = (HEADER_SIZE + tables.GetBytes().size() + DATA_ALIGNMENT - 1) / DATA_ALIGNMENT * DATA_ALIGNMENT;
        header.AddLe(NPackField::Fit<quint32>(dataStart));

        NPackLayout layout;
        layout.AddData(header.GetBytes());
        layout.AddData(tables.GetBytes());
        layout.Align(DATA_ALIGNMENT);
        layout.AddLayout(data);
        return layout;
    }

private:
    struct NLinks
    {
        quint32 next = NO_OFFSET;
        quint32 firstFolder = NO_OFFSET;
        quint32 firstFile = NO_OFFSET;
    };

    void PlaceNodes()
    {
        constexpr quint64 FOLDER_SIZE = 0x18;
        constexpr quint64 FILE_SIZE = 0x20;
        quint64 folderEnd = 0;
        quint64 fileEnd = 0;
        for(const auto& node : this->tree.GetNodes())
        {
            if(node->item && node->item->IsLink())
            {
                ThrowUnsupported(node->item->path);
            }
            const quint64 nameSize = (static_cast<quint64>(node->name.size()) * sizeof(quint16) + 3) / 4 * 4;
            quint64& end = node->IsDirectory() ? folderEnd : fileEnd;
            this->places[node->index] = NPackField::Fit<quint32>(end);
            end += (node->IsDirectory() ? FOLDER_SIZE : FILE_SIZE) + nameSize;
            (node->IsDirectory() ? this->folders : this->files).push_back(node.get());
        }
        for(const NPackNode* const folder : this->folders)
        {
            LinkChildren(*folder);
        }
    }

    [[nodiscard]] quint32 GetPlace(const NPackNode* node) const
    {
        return this->places[node->index];
    }

    // Finds the first child of a folder and the next one after each child. Folders and files have links of their own.
    void LinkChildren(const NPackNode& folder)
    {
        NLinks& links = this->links[folder.index];
        for(const NPackNode* const child : folder.children | std::views::reverse)
        {
            quint32& first = child->IsDirectory() ? links.firstFolder : links.firstFile;
            this->links[child->index].next = first;
            first = GetPlace(child);
        }
    }

    static void AddName(NByteBuilder& list, const NPackNode& node)
    {
        const QByteArray name = GetName(node);
        list.AddLe(static_cast<quint32>(name.size()));
        list.AddBytes(name);
        list.Pad(sizeof(quint32));
    }

    NPackTree tree;
    std::vector<quint32> places; // in the list of folders or files
    std::vector<NLinks> links;
    std::vector<const NPackNode*> folders;
    std::vector<const NPackNode*> files;
};

// Reads a layout without counting it as progress, because it is read again later.
void ReadQuietly(const NPackLayout& layout, const NPackInput& input, const std::function<void(NByteSource&)>& use)
{
    const NPackMonitor silent([&input]([[maybe_unused]] quint64 size)
                              {
                                  input.GetMonitor().Advance(0); // throws if the user has canceled
                                  return true;
                              });
    const NPackInput quiet(silent);
    const NSourcePtr source = layout.Open(quiet);
    use(*source);
}

[[nodiscard]] QByteArray HashBlock(std::span<const quint8> block)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(block.data(), static_cast<qsizetype>(block.size())), QCryptographicHash::Sha256);
    return hash;
}

// The hashes of all blocks. The last one is filled up with zeros.
[[nodiscard]] QByteArray HashBlocks(NByteSource& source)
{
    QByteArray hashes;
    std::vector<quint8> block(BLOCK_SIZE);
    for(size_t size = source.ReadFully(block.data(), block.size()); size > 0; size = source.ReadFully(block.data(), block.size()))
    {
        std::fill(block.begin() + static_cast<ptrdiff_t>(size), block.end(), quint8{ 0 });
        hashes += HashBlock(block);
    }
    return hashes;
}

[[nodiscard]] QByteArray HashBlocks(const NPackLayout& layout, const NPackInput& input)
{
    QByteArray hashes;
    ReadQuietly(layout, input, [&hashes](NByteSource& source)
                {
                    hashes = HashBlocks(source);
                });
    return hashes;
}

}

NPackLayout NRomFsBuilder::MakeTree(const QList<NPackItem>& items)
{
    const NPackLayout layout = NTreeWriter(items).Make();
    return layout;
}

NRomFsBuilder::NHashed NRomFsBuilder::Make(const QList<NPackItem>& items, const NPackInput& input)
{
    constexpr quint32 VERSION = 0x10000;
    constexpr quint64 HEADER_SIZE = 0x60;
    constexpr quint32 INFO_SIZE = 0x5C;
    constexpr size_t HEAD_ALIGNMENT = 0x200;
    const NPackLayout files = MakeTree(items);

    // Hashes of the files, then hashes of those, and so on
    std::array<NPackLayout, 2> levels;
    levels[1].AddData(HashBlocks(files, input));
    levels[0].AddData(HashBlocks(levels[1], input));
    const QByteArray top = HashBlocks(levels[0], input);

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("IVFC"));
    header.AddLe(VERSION);
    header.AddLe(static_cast<quint32>(top.size()));
    quint64 position = 0;
    for(const quint64 size : { levels[0].GetSize(), levels[1].GetSize(), files.GetSize() })
    {
        header.AddLe(position);
        header.AddLe(size);
        header.AddLe(BLOCK_BITS);
        header.AddLe(quint32{ 0 });
        position += (size + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE;
    }
    header.AddLe(INFO_SIZE);
    header.AddLe(quint32{ 0 });
    header.Pad(HEADER_SIZE);
    header.AddBytes(top);
    header.Pad(HEAD_ALIGNMENT);

    NHashed result;
    result.head = QByteArray(reinterpret_cast<const char*>(header.GetBytes().data()), static_cast<qsizetype>(header.GetBytes().size()));
    result.layout.AddData(result.head);
    for(const NPackLayout& part : { files, levels[0], levels[1] })
    {
        result.layout.Align(BLOCK_SIZE);
        result.layout.AddLayout(part);
    }
    result.layout.Align(BLOCK_SIZE);
    return result;
}

QByteArray NRomFsBuilder::Hash(const NPackLayout& layout, const NPackInput& input)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    ReadQuietly(layout, input, [&hash](NByteSource& source)
                {
                    std::vector<quint8> block(BLOCK_SIZE);
                    for(size_t size = source.Read(block.data(), block.size()); size > 0; size = source.Read(block.data(), block.size()))
                    {
                        hash.addData(QByteArrayView(block.data(), static_cast<qsizetype>(size)));
                    }
                });
    const QByteArray result = hash.result();
    return result;
}

}
