#pragma once

#include "NArchiveWriter.h"
#include "NPackLayout.h"

namespace NoAdZip
{

enum class NDiskTable
{
    NONE, // one volume from the first sector on, as on USB sticks
    MBR,
    GPT
};

// The content of a new disk: an image that exists already, or a FAT volume with the files.
// Folders with the names partition-1 and so on, which this app makes when it unpacks a disk, become partitions again.
class NDiskLayout final
{
public:
    NDiskLayout() = delete;

    static constexpr QLatin1StringView SIZE_SLOT{ "diskSize" };

    // The places for the files and for the size of the disk
    [[nodiscard]] static QList<NPackSlot> GetSlots();
    // The size that the user typed, in megabytes or as in 4G. 0 if there is none
    [[nodiscard]] static quint64 ReadSize(const QString& text);
    // True if the only file is the image of a disk
    [[nodiscard]] static bool IsImage(const QList<NPackItem>& items);
    [[nodiscard]] static NPackLayout Make(const NPackJob& job, NDiskTable table, bool canBeFloppy);

private:
    struct NPartition
    {
        NPackLayout layout;
        bool isFat32 = false;
        bool isFat = false;
        quint64 start = 0;
    };

    [[nodiscard]] static std::vector<QList<NPackItem>> SplitPartitions(const QList<NPackItem>& items);
    [[nodiscard]] static std::vector<quint8> MakeMbr(const std::vector<NPartition>& partitions, quint64 protectedSize);
    // The table and its header. isBackup: the copy at the end of the disk
    [[nodiscard]] static std::vector<quint8> MakeGpt(const std::vector<NPartition>& partitions, quint64 diskSize, bool isBackup);
};

}
