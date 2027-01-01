#include "NUbiWriter.h"

#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDiskLayout.h"
#include "NFlashLayout.h"
#include "NUbifsBuilder.h"
#include "NVolumeWriter.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 TABLE_VOLUME = 0x7FFFEFFF; // the list of volumes
constexpr quint32 TABLE_BLOCKS = 2;          // two copies of it
constexpr quint32 MAX_VOLUMES = 128;
constexpr quint32 ITEM_SIZE = 172;
constexpr quint8 TYPE_DYNAMIC = 1;
constexpr quint32 SUM_START = 0xFFFFFFFF;

struct NVolumeInfo
{
    QByteArray name;
    quint32 blockCount = 0;
};

// Images that are already the content of a volume
[[nodiscard]] bool IsVolumeImage(const NPackItem& item)
{
    constexpr std::array SUFFIXES{ QLatin1StringView(".ubifs"), QLatin1StringView(".squashfs"), QLatin1StringView(".sqsh"), QLatin1StringView(".img") };
    const bool isImage = !item.isDirectory && !item.IsLink() && std::ranges::any_of(SUFFIXES, [&item](QLatin1StringView suffix)
                                                                                    {
                                                                                        return item.path.endsWith(suffix, Qt::CaseInsensitive);
                                                                                    });
    return isImage;
}

// Puts the blocks of volumes into erase blocks, which start with two headers.
class NBlockWriter final
{
public:
    NBlockWriter(NFileWriter& out, const NFlashLayout::NFlash& flash)
        : out(out)
        , flash(flash)
        , image(QRandomGenerator::global()->generate())
    {
    }

    void Write(quint32 volume, quint32 block, std::span<const quint8> data)
    {
        constexpr quint8 VERSION = 1;
        constexpr quint8 REJECT = 5; // what programs should do that do not know the volume
        constexpr size_t CHECKED = 60;
        const quint32 secondHeader = this->flash.dataStart / 2;
        NByteBuilder head;
        head.AddBytes(QByteArrayLiteral("UBI#"));
        head.AddU8(VERSION);
        head.Pad(16); // has not been erased yet
        head.AddBe(secondHeader);
        head.AddBe(this->flash.dataStart);
        head.AddBe(this->image);
        head.Pad(CHECKED);
        head.AddBe(NFlashLayout::GetSum(head.GetBytes(), SUM_START));
        NByteBuilder second;
        second.AddBytes(QByteArrayLiteral("UBI!"));
        second.AddU8(VERSION);
        second.AddU8(TYPE_DYNAMIC);
        second.AddU8(0);
        second.AddU8(volume == TABLE_VOLUME ? REJECT : 0);
        second.AddBe(volume);
        second.AddBe(block);
        second.Pad(CHECKED);
        second.AddBe(NFlashLayout::GetSum(second.GetBytes(), SUM_START));
        std::vector<quint8> bytes = head.GetBytes();
        bytes.resize(secondHeader, EMPTY);
        bytes.insert(bytes.end(), second.GetBytes().begin(), second.GetBytes().end());
        bytes.resize(this->flash.dataStart, EMPTY);
        bytes.insert(bytes.end(), data.begin(), data.end());
        bytes.resize(this->flash.eraseSize, EMPTY);
        this->out.Write(bytes);
    }

    // The content of an erase block that was written before
    void Replace(quint64 index, std::span<const quint8> data)
    {
        this->out.WriteAt(index * this->flash.eraseSize + this->flash.dataStart, data);
    }

private:
    static constexpr quint8 EMPTY = 0xFF;

    NFileWriter& out;
    NFlashLayout::NFlash flash;
    quint32 image;
};

[[nodiscard]] std::vector<quint8> MakeTable(const std::vector<NVolumeInfo>& volumes, quint32 itemCount)
{
    constexpr size_t NAME_SIZE = 128;
    constexpr quint8 CAN_GROW = 1;
    NByteBuilder table;
    for(quint32 index = 0; index < itemCount; index++)
    {
        NByteBuilder item;
        if(index < volumes.size())
        {
            const NVolumeInfo& volume = volumes[index];
            const QByteArray name = volume.name.left(static_cast<qsizetype>(NAME_SIZE) - 1);
            item.AddBe(volume.blockCount);
            item.AddBe(quint32{ 1 }); // alignment
            item.AddBe(quint32{ 0 });
            item.AddU8(TYPE_DYNAMIC);
            item.AddU8(0);
            item.AddBe(static_cast<quint16>(name.size()));
            item.AddBytes(name);
            item.AddBytes(QByteArray(static_cast<qsizetype>(NAME_SIZE) - name.size(), '\0'));
            item.AddU8(index + 1 == volumes.size() ? CAN_GROW : 0); // the last one gets the rest of the memory
        }
        item.Pad(ITEM_SIZE - sizeof(quint32));
        item.AddBytes(QByteArray(static_cast<qsizetype>(ITEM_SIZE - sizeof(quint32) - item.GetBytes().size()), '\0'));
        item.AddBe(NFlashLayout::GetSum(item.GetBytes(), SUM_START));
        table.AddBytes(item.GetBytes());
    }
    return table.GetBytes();
}

}

QStringList NUbiWriter::GetSuffixes() const
{
    return { QStringLiteral("ubi") };
}

QList<NPackSlot> NUbiWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NVolumeWriter(NVolumeKind::UBIFS).GetSlots(QStringLiteral("ubifs"));
    return places;
}

bool NUbiWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NUbiWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NFlashLayout::NFlash flash = NFlashLayout::ReadFlash(job);
    const quint32 blockSize = flash.eraseSize - flash.dataStart;
    NBlockWriter writer(out, flash);
    const std::vector<quint8> emptyBlock(blockSize, 0xFF);
    for(quint32 copy = 0; copy < TABLE_BLOCKS; copy++)
    {
        writer.Write(TABLE_VOLUME, copy, emptyBlock);
    }
    std::vector<NVolumeInfo> volumes;
    quint64 usedBlocks = TABLE_BLOCKS;
    const quint32 maxBlocks = static_cast<quint32>(NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)) / flash.eraseSize);
    const auto addFiles = [&](const QList<NPackItem>& items, const QByteArray& name)
    {
        NPackJob volumeJob = job;
        volumeJob.items = items;
        const quint32 volume = static_cast<quint32>(volumes.size());
        quint32 written = 0;
        NUbifsBuilder builder(volumeJob, input, { blockSize, flash.pageSize, maxBlocks }, [&](quint32 block, std::span<const quint8> data)
                              {
                                  if(block < written)
                                  {
                                      writer.Replace(usedBlocks + block, data);
                                      return;
                                  }
                                  writer.Write(volume, block, data);
                                  written++;
                              });
        const quint32 count = builder.Write();
        volumes.push_back({ name, count });
        usedBlocks += count;
    };
    const auto addImage = [&](const NPackItem& item)
    {
        const NSourcePtr source = input.Open(item);
        std::vector<quint8> buffer(blockSize);
        quint32 count = 0;
        size_t size = source->ReadFully(buffer.data(), buffer.size());
        while(size > 0)
        {
            writer.Write(static_cast<quint32>(volumes.size()), count++, std::span(buffer).first(size));
            input.GetMonitor().Advance(size);
            size = source->ReadFully(buffer.data(), buffer.size());
        }
        volumes.push_back({ item.path.section(QLatin1Char('.'), 0, -2).toUtf8(), std::max(count, 1U) });
        usedBlocks += count;
    };

    // With several volumes, each one is a folder or an image at the top.
    bool hasImages = false;
    bool hasOthers = false;
    for(const NPackItem& item : job.items)
    {
        if(!item.path.contains(QLatin1Char('/')))
        {
            const bool isImage = IsVolumeImage(item);
            hasImages = hasImages || isImage;
            hasOthers = hasOthers || (!isImage && !item.isDirectory);
        }
    }
    if(!hasImages || hasOthers)
    {
        addFiles(job.items, QByteArrayLiteral("rootfs"));
    }
    else
    {
        for(const NPackItem& item : job.items)
        {
            if(item.path.contains(QLatin1Char('/')))
            {
                continue;
            }
            if(!item.isDirectory)
            {
                addImage(item);
                continue;
            }
            QList<NPackItem> items;
            const QString prefix = item.path + QLatin1Char('/');
            for(const NPackItem& child : job.items)
            {
                if(child.path.startsWith(prefix))
                {
                    items.push_back(child);
                    items.back().path = child.path.sliced(prefix.size());
                }
            }
            addFiles(items, item.path.toUtf8());
        }
    }
    const quint32 itemCount = std::min(MAX_VOLUMES, blockSize / ITEM_SIZE);
    if(volumes.size() > itemCount)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const std::vector<quint8> table = MakeTable(volumes, itemCount);
    for(quint32 copy = 0; copy < TABLE_BLOCKS; copy++)
    {
        writer.Replace(copy, table);
    }
}

}
