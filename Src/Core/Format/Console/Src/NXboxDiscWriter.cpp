#include "NXboxDiscWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 2048;
constexpr quint64 DESCRIPTOR_SECTOR = 32;

[[nodiscard]] constexpr quint64 CountSectors(quint64 size)
{
    return (size + SECTOR_SIZE - 1) / SECTOR_SIZE;
}

// The entries of a folder are a tree, sorted by name without regard to capital letters.
class NFolderBuilder final
{
public:
    using NGetPlace = std::function<std::pair<quint32, quint32>(const NPackNode& node)>; // sector and size

    explicit NFolderBuilder(const NPackNode& folder)
        : nodes(folder.children)
    {
        std::ranges::sort(this->nodes, {}, [](const NPackNode* node)
                          {
                              return node->name.toUtf8().toUpper();
                          });
        this->places.resize(this->nodes.size());
        Place(0, this->nodes.size());
        this->size = std::max<quint64>(CountSectors(this->end), 1) * SECTOR_SIZE;
    }

    [[nodiscard]] quint64 GetSize() const
    {
        return this->size;
    }

    [[nodiscard]] std::vector<quint8> Make(const NGetPlace& getPlace) const
    {
        constexpr quint8 FILLER = 0xFF;
        std::vector<quint8> bytes(static_cast<size_t>(this->size), FILLER);
        Fill(0, this->nodes.size(), getPlace, bytes);
        return bytes;
    }

private:
    static constexpr quint64 UNIT = 4;
    static constexpr quint64 ENTRY_SIZE = 14; // and the name

    [[nodiscard]] static size_t GetMiddle(size_t first, size_t last)
    {
        return first + (last - first) / 2;
    }

    // The middle of each part is the parent of both halves. No entry goes from one sector into the next.
    void Place(size_t first, size_t last)
    {
        constexpr qsizetype MAX_NAME_SIZE = 255;
        if(first == last)
        {
            return;
        }
        const size_t middle = GetMiddle(first, last);
        const QByteArray name = this->nodes[middle]->name.toUtf8();
        if(name.size() > MAX_NAME_SIZE || this->nodes[middle]->item->IsLink())
        {
            ThrowUnsupported(this->nodes[middle]->item->path);
        }
        const quint64 entrySize = (ENTRY_SIZE + static_cast<quint64>(name.size()) + UNIT - 1) / UNIT * UNIT;
        if(this->end / SECTOR_SIZE != (this->end + entrySize - 1) / SECTOR_SIZE)
        {
            this->end = CountSectors(this->end) * SECTOR_SIZE;
        }
        this->places[middle] = NPackField::Fit<quint16>(this->end / UNIT);
        this->end += entrySize;
        Place(first, middle);
        Place(middle + 1, last);
    }

    void Fill(size_t first, size_t last, const NGetPlace& getPlace, std::vector<quint8>& bytes) const
    {
        constexpr quint8 IS_FOLDER = 0x10;
        constexpr quint8 IS_FILE = 0x20;
        if(first == last)
        {
            return;
        }
        const size_t middle = GetMiddle(first, last);
        const NPackNode& node = *this->nodes[middle];
        const auto [sector, nodeSize] = getPlace(node);
        const QByteArray name = node.name.toUtf8();
        const auto getChild = [this](size_t start, size_t stop)
        {
            return start == stop ? quint16{ 0 } : this->places[GetMiddle(start, stop)];
        };
        NByteBuilder entry;
        entry.AddLe(getChild(first, middle));
        entry.AddLe(getChild(middle + 1, last));
        entry.AddLe(sector);
        entry.AddLe(nodeSize);
        entry.AddU8(node.IsDirectory() ? IS_FOLDER : IS_FILE);
        entry.AddU8(static_cast<quint8>(name.size()));
        entry.AddBytes(name);
        std::ranges::copy(entry.GetBytes(), bytes.begin() + static_cast<ptrdiff_t>(this->places[middle] * UNIT));
        Fill(first, middle, getPlace, bytes);
        Fill(middle + 1, last, getPlace, bytes);
    }

    std::vector<NPackNode*> nodes;
    std::vector<quint16> places; // of the entries, in units
    quint64 end = 0;
    quint64 size = 0;
};

}

QStringList NXboxDiscWriter::GetSuffixes() const
{
    return { QStringLiteral("xiso") };
}

bool NXboxDiscWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NXboxDiscWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr qint64 SECONDS_BEFORE_1970 = 11'644'473'600; // since 1601
    constexpr quint64 UNITS_IN_SECOND = 10'000'000;
    constexpr quint64 DISC_UNIT = 0x10000; // Discs have whole blocks.
    const NPackTree tree(job.items);
    std::vector<std::pair<quint32, quint32>> places(tree.GetNodes().size());
    std::map<size_t, NFolderBuilder> folders;
    quint64 sector = DESCRIPTOR_SECTOR + 1;
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        quint64 size = node->IsDirectory() ? 0 : node->item->size;
        if(node->IsDirectory())
        {
            size = folders.emplace(node->index, NFolderBuilder(*node)).first->second.GetSize();
        }
        places[node->index] = { NPackField::Fit<quint32>(sector), NPackField::Fit<quint32>(size) };
        sector += CountSectors(size);
    }
    NByteBuilder descriptor;
    const QByteArray magic = QByteArrayLiteral("MICROSOFT*XBOX*MEDIA");
    descriptor.AddBytes(magic);
    descriptor.AddLe(places.front().first);
    descriptor.AddLe(places.front().second);
    descriptor.AddLe(static_cast<quint64>(QDateTime::currentSecsSinceEpoch() + SECONDS_BEFORE_1970) * UNITS_IN_SECOND);
    descriptor.AddBytes(QByteArray(static_cast<qsizetype>(SECTOR_SIZE - descriptor.GetBytes().size()) - magic.size(), '\0'));
    descriptor.AddBytes(magic);

    NPackLayout disc;
    disc.AddZeros(DESCRIPTOR_SECTOR * SECTOR_SIZE);
    disc.AddData(descriptor.GetBytes());
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(node->IsDirectory())
        {
            disc.AddData(folders.at(node->index).Make([&places](const NPackNode& child)
                                                      {
                                                          return places[child.index];
                                                      }));
        }
        else
        {
            disc.AddFile(*node->item);
            disc.Align(SECTOR_SIZE);
        }
    }
    disc.Align(DISC_UNIT);
    disc.Write(input, out);
}

}
