#pragma once

#include <QHash>

#include "NContainer.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads the headers of an Apple Archive (.aar, .yaa). Each file has a list of fields, and its data follows.
class NAppleArchiveParser final
{
public:
    explicit NAppleArchiveParser(const NContainer& container);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NHeader
    {
        char kind = 0;
        NArchiveEntry entry;
        NPackedFile file;
        bool hasData = false;
        quint64 cluster = 0; // files with the same number are the same file, or have the same data
        quint64 blobSize = 0;
    };

    // Returns false at the end of the archive.
    [[nodiscard]] bool ReadHeader(NHeader& header);
    void ReadEntries();

    const NContainer& container;
    std::unique_ptr<NPackedReader> reader;
    std::unique_ptr<NInputBuffer> input;
    QHash<quint64, qsizetype> clusters;                      // the entry with the data
    std::vector<std::pair<qsizetype, quint64>> emptyEntries; // entry and cluster
};

}
