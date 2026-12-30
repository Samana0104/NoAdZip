#pragma once

#include <QHash>

#include "NContainer.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads the headers of a cpio archive: the binary, "odc", "newc", and "crc" formats.
class NCpioParser final
{
public:
    // Enough bytes for IsMatch
    static constexpr size_t MAGIC_SIZE = 6;

    explicit NCpioParser(const NContainer& container);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NHeader
    {
        quint64 device = 0;
        quint64 inode = 0;
        quint32 mode = 0;
        quint64 linkCount = 0;
        qint64 modified = 0;
        quint64 size = 0;
        quint64 alignment = 1; // of the name and of the data
        QByteArray name;
    };

    // Returns false at the end of the archive.
    [[nodiscard]] bool ReadHeader(NHeader& header);
    void ReadBinary(NHeader& header, bool isBigEndian);
    void ReadEntries();
    void ReadEntry(const NHeader& header);
    // Files with several names have their data only once.
    void ResolveHardLinks();
    void Align(quint64 alignment);

    struct NLinkGroup
    {
        qsizetype dataEntry = -1;
        std::vector<qsizetype> emptyEntries;
    };

    const NContainer& container;
    std::unique_ptr<NPackedReader> reader;
    std::unique_ptr<NInputBuffer> input;
    QHash<std::pair<quint64, quint64>, NLinkGroup> linkGroups; // by device and inode
};

}
