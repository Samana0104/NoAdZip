#pragma once

#include "NFileReader.h"
#include "NRunSource.h"
#include "NVolume.h"

namespace NoAdZip
{

// The old and the fast file system of the Amiga, on floppy disks and hard disks
class NAmigaVolume final : public NVolume
{
public:
    explicit NAmigaVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    static constexpr quint64 BLOCK_SIZE = 512;
    static constexpr quint64 TABLE_ITEMS = 72;    // of files and folders
    static constexpr quint64 OLD_DATA_SIZE = 488; // in a block of the old file system

    // The place of a name in the table of its folder
    [[nodiscard]] static quint32 GetHash(const QByteArray& name, bool isInternational);
    // The first day of the Amiga, in local time
    [[nodiscard]] static QDateTime GetFirstDay();

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    // Throws DAMAGED if it is not one of a file or a folder.
    [[nodiscard]] QByteArray ReadHeader(quint64 block) const;
    [[nodiscard]] QByteArray ReadName(const QByteArray& header) const;
    // The header of the file that a hard link stands for
    [[nodiscard]] QByteArray FollowLinks(QByteArray header) const;

    NFileReaderPtr file;
    quint64 rootBlock = 0;
    bool isFast = false;
    bool hasLongNames = false;
};

}
