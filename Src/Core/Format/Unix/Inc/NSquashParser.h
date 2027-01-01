#pragma once

#include <QByteArray>
#include <QHash>
#include <QSet>

#include "NPackedReader.h"
#include "NSquashImage.h"

namespace NoAdZip
{

// Reads the directories of a SquashFS image.
class NSquashParser final
{
public:
    NSquashParser(NFileReaderPtr file, quint64 start);

    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    // Reads numbers from metadata, which goes on over the borders of its blocks.
    class NCursor;

    struct NNode
    {
        quint32 number = 0; // files with the same number are hard links
        NArchiveEntry entry;
        bool isSpecial = false; // a device, pipe, or socket
        NSquashFile file;
        quint64 listOffset = 0; // of a directory: block and position in it, from the start of the table
        quint32 listPosition = 0;
        quint32 listSize = 0;
    };

    [[nodiscard]] NNode ReadNode(quint64 blockOffset, quint32 position);
    void ReadFileNode(NNode& node, NCursor& cursor, bool isExtended);
    void ReadDirectory(const NNode& directory, const QString& prefix, int depth);
    void AddNode(NNode node);

    std::shared_ptr<NSquashImage> image;
    std::unique_ptr<NPackedReader> reader;
    QHash<quint64, std::pair<QByteArray, quint64>> blocks; // metadata that was read before, by offset
    QSet<quint32> visited;                                 // directories, to find loops
    QHash<quint32, qsizetype> files;                       // entries by number, to find hard links
};

}
