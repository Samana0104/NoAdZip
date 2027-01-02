#pragma once

#include "NFileReader.h"
#include "NVolume.h"

namespace NoAdZip
{

// Disks of the Commodore 64 and the drives after its first one (1541, 1571, 1581)
class NCommodoreVolume final : public NVolume
{
public:
    explicit NCommodoreVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

    enum class NDrive
    {
        D64,
        D71, // two sides
        D81
    };

    static constexpr quint64 SECTOR_SIZE = 256;
    static constexpr quint64 DATA_SIZE = 254; // without the link to the next sector

    [[nodiscard]] static int GetTrackCount(NDrive drive);
    [[nodiscard]] static int GetSectorCount(NDrive drive, int track);
    // Throws DAMAGED for places outside of the disk.
    [[nodiscard]] static quint64 GetOffset(NDrive drive, int track, int sector, quint64 diskSize);

    // Letters of the Commodore, with small ones at the place of the large ones
    [[nodiscard]] static QString DecodeName(const QByteArray& name);
    // Returns nullopt if there are letters that it does not have.
    [[nodiscard]] static std::optional<QByteArray> EncodeName(const QString& name);

private:
    [[nodiscard]] std::vector<quint64> ReadChain(int track, int sector, quint64& size) const;

    NFileReaderPtr file;
    NDrive drive;
    struct NFile
    {
        int track = 0;
        int sector = 0;
    };
    std::vector<NFile> files;
};

}
