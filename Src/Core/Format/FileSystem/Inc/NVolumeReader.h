#pragma once

#include <QHash>
#include <QSet>

#include "NArchiveReader.h"
#include "NVolume.h"

namespace NoAdZip
{

// Lists all files of a file system when it is made. Where their data is gets read only for extracting, because a disk can have millions of files.
class NVolumeReader final : public NArchiveReader
{
public:
    explicit NVolumeReader(NVolumePtr volume);

    [[nodiscard]] size_t GetGroupCount() const override;
    [[nodiscard]] std::optional<NArchiveError> GetListError() const override;
    void ReadGroup(size_t group, NEntrySink& sink) const override;

private:
    struct NFile
    {
        qsizetype entry;
        quint64 id;
    };

    void AddDirectory(quint64 id, const QString& path, int depth);
    void AddNode(const NVolume::NName& name, const QString& path, int depth);

    NVolumePtr volume;
    std::vector<NFile> files; // with data. Each one is a group.
    std::optional<NArchiveError> listError;
    // Only used while listing
    QSet<quint64> directories;
    QHash<quint64, qsizetype> linkedFiles; // the first entry of files with several names
    qint64 textSize = 0;                   // characters of all paths
};

}
