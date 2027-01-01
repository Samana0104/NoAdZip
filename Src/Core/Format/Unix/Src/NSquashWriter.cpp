#include "NSquashWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NLz4Encoder.h"
#include "NLzoEncoder.h"
#include "NPackTree.h"
#include "NParallelEncoder.h"
#include "NSquashTables.h"
#include "NTimeEncoder.h"
#include "NXzEncoder.h"
#include "NZlibEncoder.h"
#include "NZstdEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCK_SIZE = 128 * 1024;
constexpr quint32 STORED_FLAG = 0x01000000;
constexpr QLatin1StringView RUNTIME{ "runtime" };
constexpr QLatin1StringView METHOD{ "method" };
constexpr QLatin1StringView APP_IMAGE{ "appimage" };

enum class NSquashMethod : quint16
{
    GZIP = 1,
    LZO = 3,
    XZ = 4,
    LZ4 = 5,
    ZSTD = 6
};

struct NMethodName
{
    QLatin1String name;
    NSquashMethod method;
};

constexpr std::array METHODS{
    NMethodName{ QLatin1String("gzip"), NSquashMethod::GZIP },
    NMethodName{ QLatin1String("xz"), NSquashMethod::XZ },
    NMethodName{ QLatin1String("zstd"), NSquashMethod::ZSTD },
    NMethodName{ QLatin1String("lz4"), NSquashMethod::LZ4 },
    NMethodName{ QLatin1String("lzo"), NSquashMethod::LZO },
};

NSquashMethod GetMethod(const QString& name)
{
    const auto found = std::ranges::find(METHODS, name, &NMethodName::name);
    return found != METHODS.end() ? found->method : NSquashMethod::GZIP;
}

NChunkPacker::NPack MakePacker(NSquashMethod method, NPackLevel level)
{
    return [method, level](std::span<const quint8> data)
    {
        std::vector<quint8> packed;
        switch(method)
        {
        case NSquashMethod::GZIP:
            packed = NZlibEncoder::Pack(data, level);
            break;
        case NSquashMethod::XZ:
        {
            NXzEncoder encoder(level, false, BLOCK_SIZE);
            packed = NParallelEncoder::Pack(data, encoder);
            break;
        }
        case NSquashMethod::LZO:
            packed = NLzoEncoder::PackBlock(data, level);
            break;
        case NSquashMethod::LZ4:
            packed = NLz4Encoder::PackBlock(data, level);
            break;
        case NSquashMethod::ZSTD:
        {
            NZstdEncoder encoder(level);
            packed = NParallelEncoder::Pack(data, encoder);
            break;
        }
        }
        return packed;
    };
}

// Writes the data of all files, and notes where it is.
class NSquashData final
{
public:
    NSquashData(const NPackTree& tree, const NPackInput& input, NChunkPacker::NPack pack, NFileWriter& out, quint64 imageStart)
        : input(input)
        , pack(std::move(pack))
        , out(out)
        , imageStart(imageStart)
        , files(tree.GetNodes().size())
        , pool(std::max(1U, std::thread::hardware_concurrency()))
    {
        for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
        {
            if(!node->IsDirectory() && !node->item->IsLink() && node->item->size > 0)
            {
                AddFile(*node);
            }
        }
        EndFragment();
        this->pool.Finish();
    }

    [[nodiscard]] const std::vector<NSquashPackedFile>& GetFiles() const
    {
        return this->files;
    }

    // The start and the size of each block that small files share
    [[nodiscard]] const std::vector<std::pair<quint64, quint32>>& GetFragments() const
    {
        return this->fragments;
    }

private:
    void AddFile(const NPackNode& node)
    {
        NSquashPackedFile& file = this->files[node.index];
        const size_t size = static_cast<size_t>(node.item->size);
        const NSourcePtr source = this->input.Open(*node.item);
        if(node.item->size < BLOCK_SIZE)
        {
            if(this->pending.size() + size > BLOCK_SIZE)
            {
                EndFragment();
            }
            file.fragment = this->fragmentCount;
            file.fragmentOffset = static_cast<quint32>(this->pending.size());
            this->pending.resize(this->pending.size() + size);
            source->ReadExact(this->pending.data() + file.fragmentOffset, size);
            this->input.GetMonitor().Advance(size);
            return;
        }
        this->pool.AddStep([this, &file]
                           {
                               file.start = GetPos();
                           });
        NChunkPacker::Add(*source, BLOCK_SIZE, &this->input.GetMonitor(), this->pack, [this, &file](std::span<const quint8> chunk, std::vector<quint8>& packed)
                          {
                              const bool isZero = std::ranges::all_of(chunk, [](quint8 value)
                                                                      {
                                                                          return value == 0;
                                                                      });
                              if(isZero)
                              {
                                  file.sparseSize += chunk.size();
                                  file.blockSizes.push_back(0);
                              }
                              else
                              {
                                  file.blockSizes.push_back(WriteBlock(chunk, packed));
                              }
                          },
                          this->pool);
    }

    void EndFragment()
    {
        if(this->pending.empty())
        {
            return;
        }
        this->fragmentCount++;
        this->pool.Add([this, data = std::move(this->pending)]
                       {
                           return [this, data, packed = this->pack(data)]
                           {
                               const quint64 start = GetPos();
                               this->fragments.emplace_back(start, WriteBlock(data, packed));
                           };
                       });
        this->pending.clear();
    }

    [[nodiscard]] quint32 WriteBlock(std::span<const quint8> data, const std::vector<quint8>& packed)
    {
        const bool isPacked = !packed.empty() && packed.size() < data.size();
        this->out.Write(isPacked ? std::span<const quint8>(packed) : data);
        return static_cast<quint32>(isPacked ? packed.size() : data.size() | STORED_FLAG);
    }

    [[nodiscard]] quint64 GetPos() const
    {
        return this->out.GetPos() - this->imageStart;
    }

    const NPackInput& input;
    NChunkPacker::NPack pack;
    NFileWriter& out;
    quint64 imageStart;
    std::vector<NSquashPackedFile> files;
    std::vector<std::pair<quint64, quint32>> fragments;
    quint32 fragmentCount = 0; // that are full
    std::vector<quint8> pending;
    NOrderedPool pool; // the last member, because its threads use the others
};

}

QStringList NSquashWriter::GetSuffixes() const
{
    return { QStringLiteral("squashfs"), QStringLiteral("sqsh"), QStringLiteral("sfs"), QStringLiteral("snap"), APP_IMAGE };
}

QList<NPackSlot> NSquashWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places{ { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
    if(suffix == APP_IMAGE)
    {
        places.push_back({ RUNTIME, NSlotKind::ONE_FILE, { QStringLiteral("runtime"), QStringLiteral("runtime-*") }, true, {}, {} });
    }
    places.push_back({ METHOD, NSlotKind::CHOICE, {}, false, { QStringLiteral("gzip"), QStringLiteral("xz"), QStringLiteral("zstd"), QStringLiteral("lz4"), QStringLiteral("lzo") }, suffix == QLatin1StringView("snap") ? QStringLiteral("xz") : QStringLiteral("gzip") });
    return places;
}

bool NSquashWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NSquashWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 MAGIC = 0x73717368; // "hsqs"
    constexpr size_t HEADER_SIZE = 96;
    constexpr quint16 FLAG_NO_ATTRIBUTES = 0x0200;
    constexpr quint16 FLAG_OPTIONS = 0x0400;
    constexpr quint64 NO_TABLE = std::numeric_limits<quint64>::max();
    constexpr size_t IMAGE_ALIGNMENT = 4096;
    if(const NPackItem* runtime = job.FindFile(RUNTIME))
    {
        input.Copy(*runtime, out);
    }
    QList<NPackItem> items = job.items;
    items.removeIf([](const NPackItem& item)
                   {
                       return item.slot == RUNTIME;
                   });
    const NPackTree tree(items);
    const NSquashMethod method = GetMethod(job.values.value(METHOD));
    const NChunkPacker::NPack pack = MakePacker(method, job.level);
    const quint64 start = out.GetPos();
    const auto getPos = [&out, start]
    {
        return out.GetPos() - start;
    };
    out.Write(std::vector<quint8>(HEADER_SIZE));
    if(method == NSquashMethod::LZ4)
    {
        // The only method that always needs its options
        constexpr quint16 STORED_OPTIONS = 0x8008;
        constexpr quint32 LZ4_VERSION = 1;
        NByteBuilder options;
        options.AddLe(STORED_OPTIONS);
        options.AddLe(LZ4_VERSION);
        options.AddLe(quint32{ 0 });
        out.Write(options.GetBytes());
    }
    const NSquashData data(tree, input, pack, out, start);
    NSquashMetadata inodes(pack);
    NSquashMetadata folders(pack);
    const NSquashTables tables(tree, data.GetFiles(), inodes, folders);
    const quint64 inodeTable = getPos();
    inodes.Finish(out);
    const quint64 folderTable = getPos();
    folders.Finish(out);

    // These tables have a list of their blocks behind them.
    const auto writeTable = [&](std::span<const quint8> content)
    {
        NSquashMetadata table(pack);
        table.Add(content);
        const quint64 tableStart = getPos();
        NByteBuilder index;
        for(const quint64 blockStart : table.Finish(out))
        {
            index.AddLe(tableStart + blockStart);
        }
        const quint64 indexStart = getPos();
        out.Write(index.GetBytes());
        return indexStart;
    };
    NByteBuilder fragments;
    for(const auto& [fragmentStart, size] : data.GetFragments())
    {
        fragments.AddLe(fragmentStart);
        fragments.AddLe(size);
        fragments.AddLe(quint32{ 0 });
    }
    const quint64 fragmentTable = writeTable(fragments.GetBytes());
    const quint64 ownerTable = writeTable(std::vector<quint8>(sizeof(quint32))); // only root
    const quint64 usedSize = getPos();
    out.Write(std::vector<quint8>((0 - usedSize) % IMAGE_ALIGNMENT));

    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddLe(static_cast<quint32>(tree.GetNodes().size()));
    header.AddLe(static_cast<quint32>(NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc())));
    header.AddLe(static_cast<quint32>(BLOCK_SIZE));
    header.AddLe(static_cast<quint32>(data.GetFragments().size()));
    header.AddLe(static_cast<quint16>(method));
    header.AddLe(static_cast<quint16>(std::countr_zero(BLOCK_SIZE)));
    header.AddLe(static_cast<quint16>(FLAG_NO_ATTRIBUTES | (method == NSquashMethod::LZ4 ? FLAG_OPTIONS : 0)));
    header.AddLe(quint16{ 1 }); // number of owners
    header.AddLe(quint16{ 4 }); // version
    header.AddLe(quint16{ 0 });
    header.AddLe(tables.GetRootInode());
    header.AddLe(usedSize);
    header.AddLe(ownerTable);
    header.AddLe(NO_TABLE); // attributes
    header.AddLe(inodeTable);
    header.AddLe(folderTable);
    header.AddLe(fragmentTable);
    header.AddLe(NO_TABLE); // for sharing over a network
    out.WriteAt(start, header.GetBytes());
}

}
