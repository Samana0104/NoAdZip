#pragma once

#include "NBtrfsStore.h"
#include "NVolume.h"

namespace NoAdZip
{

// Btrfs on one disk. Subvolumes and snapshots are folders.
class NBtrfsVolume final : public NVolume
{
public:
    explicit NBtrfsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NSubvolume
    {
        quint64 id = 0;
        NBtrfsStore::NRoot root;
    };
    struct NPlace
    {
        const NSubvolume& subvolume;
        quint64 inode;
    };

    // The numbers that this class gives out have the index of the subvolume in their highest bits.
    [[nodiscard]] quint64 AddSubvolume(quint64 id);
    [[nodiscard]] NPlace FindPlace(quint64 id) const;

    NBtrfsStore store;
    std::vector<NSubvolume> subvolumes;
    quint64 emptyCount = 0; // directories where a snapshot had a subvolume
};

}
