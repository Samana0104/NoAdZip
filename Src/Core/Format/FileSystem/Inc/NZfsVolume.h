#pragma once

#include "NVolume.h"
#include "NZfsPool.h"

namespace NoAdZip
{

// The file systems of a ZFS pool. Each one is a folder in the one above it.
class NZfsVolume final : public NVolume
{
public:
    explicit NZfsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    enum class NAttribute
    {
        MODE,
        SIZE,
        MODIFIED,
        LINKS,
        TARGET,
        OTHER
    };
    struct NAttributeKind
    {
        NAttribute attribute = NAttribute::OTHER;
        quint16 size = 0; // 0 if it changes
    };
    struct NDataset
    {
        NZfsPool::NObjectSet set;
        quint64 root = 0; // 0 for a virtual disk, which is a file
        std::map<quint16, NAttributeKind> attributes;
        std::map<quint16, std::vector<quint16>> layouts; // which attributes come in which order
        std::vector<NName> children;
    };
    struct NStat
    {
        quint32 mode = 0;
        quint64 size = 0;
        qint64 seconds = 0;
        quint64 linkCount = 1;
        QByteArray target;
    };

    // directory: an object of the main set. Returns the number of its first file, or nullopt if it has none.
    [[nodiscard]] std::optional<quint64> AddDataset(quint64 directory, int depth);
    void ReadAttributeKinds(NDataset& dataset, quint64 table) const;
    [[nodiscard]] NStat ReadStat(const NDataset& dataset, const NZfsPool::NObject& object) const;
    void AddAttributes(NStat& stat, const NDataset& dataset, const QByteArray& data) const;

    NZfsPool pool;
    std::vector<NDataset> datasets;
    quint64 root = 0;
};

}
