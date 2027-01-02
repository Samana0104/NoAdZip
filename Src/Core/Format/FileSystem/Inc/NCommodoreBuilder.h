#pragma once

#include "NArchiveWriter.h"
#include "NCommodoreVolume.h"

namespace NoAdZip
{

// Makes disks for the drives of the Commodore 64. They have no folders, and names have up to 16 letters.
class NCommodoreBuilder final
{
public:
    NCommodoreBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    void Write();

private:
    struct NPlace
    {
        int track = 0;
        int sector = 0;
    };

    void AddFile(const NPackItem& item, const QString& name);
    // The next free sector, as near to the header as possible
    [[nodiscard]] NPlace TakeSector();
    void AddHeader();
    void AddList();
    [[nodiscard]] quint8* GetSector(const NPlace& place);
    // The number of free sectors of the track, and one bit for each
    void WriteFree(quint8* count, quint8* bits, int track) const;

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    NCommodoreVolume::NDrive drive;
    int headerTrack;
    QByteArray disk;
    std::vector<std::vector<bool>> used; // by track and sector
    NPlace last;
    std::vector<QByteArray> entries; // of the list of files
};

}
