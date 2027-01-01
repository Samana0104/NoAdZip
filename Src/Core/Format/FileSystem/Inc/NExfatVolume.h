#pragma once

#include "NFileReader.h"
#include "NRunSource.h"
#include "NVolume.h"

namespace NoAdZip
{

// exFAT, the file system of memory cards
class NExfatVolume final : public NVolume
{
public:
    explicit NExfatVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NFile
    {
        quint32 cluster = 0;
        bool isInOrder = false; // the clusters follow each other, and are not in the table
        bool isDirectory = false;
        quint64 size = 0;
        quint64 validSize = 0; // what comes after this was never written
        QDateTime modified;
    };

    [[nodiscard]] std::vector<NDataRun> ReadRuns(const NFile& file, quint64 maxSize) const;
    [[nodiscard]] quint64 GetOffset(quint32 cluster, quint64 count) const;

    NFileReaderPtr file;
    quint64 tableOffset = 0;
    quint64 dataOffset = 0;
    quint64 clusterSize = 0;
    quint32 clusterCount = 0;
    std::vector<NFile> files; // the root is the first one
};

}
