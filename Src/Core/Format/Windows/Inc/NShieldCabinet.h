#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// The cabinets of InstallShield (data1.cab, data1.hdr), which have nothing in common with those of Windows
class NShieldCabinet final
{
public:
    static constexpr QByteArrayView MAGIC{ "ISc(" };

    // Opens a file. Returns nullptr if there is none.
    using NOpenFile = std::function<NFileReaderPtr(const QString& name)>;

    // open: opens one file of the set by the end of its name, such as "1.hdr" or "2.cab"
    // openNext: opens a file that lies next to the set, by its path
    explicit NShieldCabinet(const NOpenFile& open, NOpenFile openNext = {});

    // Adds all files. prefix: a folder for them, or nothing
    void AddFiles(NPackedReader& reader, const QString& prefix = {}) const;

private:
    struct NVolume
    {
        NFileReaderPtr file;
        quint32 firstFile = 0;
        quint32 lastFile = 0;
        NExtent firstPart{}; // of a file that started in the volume before
        NExtent lastPart{};  // of a file that goes on in the next volume
    };

    // Files that the setup program treats alike
    struct NGroup
    {
        QString name;
        QString folder; // on the disc, in old versions
        quint32 firstFile = 0;
        quint32 lastFile = 0;
    };

    struct NFile
    {
        quint32 name = 0;
        quint32 folder = 0;
        quint32 source = 0; // folder on the disc
        quint16 flags = 0;
        quint64 size = 0;
        quint64 packedSize = 0;
        quint64 offset = 0;
        quint32 time = 0;
        QByteArray hash;
        quint32 linkTarget = 0; // another file with the same data
        bool isLink = false;
        quint16 volume = 0;
    };

    [[nodiscard]] NVolume ReadVolume(const NFileReaderPtr& file) const;
    void ReadGroups();
    [[nodiscard]] NFile ReadFile(quint32 index) const;
    // The text at a place that counts from the table of the files
    [[nodiscard]] QString ReadText(quint64 offset) const;
    [[nodiscard]] QString ReadHeaderText(quint64 offset) const;
    // The packed data in one piece. Throws MISSING_VOLUME.
    [[nodiscard]] NFileReaderPtr FindData(quint32 index, const NFile& file) const;
    // Opens a file that is not in the cabinet. Discs of old versions have such files.
    [[nodiscard]] NFileReaderPtr FindNext(quint32 index, const NFile& file) const;
    [[nodiscard]] NSourcePtr OpenFile(quint32 index, const NFile& file) const;

    NOpenFile openNext;
    bool isOutside = false; // All files lie next to the cabinet.
    NFileReaderPtr header;
    std::vector<NVolume> volumes;
    std::vector<NGroup> groups;
    std::vector<quint32> places; // of the folders and the files of old versions
    quint32 version = 0;
    quint64 start = 0;      // of the description
    quint64 tableStart = 0; // of the table of the files
    quint64 filesStart = 0; // in new versions
    quint32 folderCount = 0;
    quint32 sourceCount = 0;
    quint32 fileCount = 0;
};

}
