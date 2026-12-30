#pragma once

#include <QByteArray>
#include <QHash>

#include "NFileSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Reads compound files. They are built like a small disk: data is in chains of sectors, and a table tells for each
// sector which one comes next.
class NCompoundParser final
{
public:
    explicit NCompoundParser(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] NArchiveReaderPtr Parse();

    // All streams by name, instead of a list of entries
    [[nodiscard]] QHash<QString, std::vector<NExtent>> FindStreams();

private:
    enum class NNodeKind : quint8
    {
        EMPTY = 0,
        FOLDER = 1,
        STREAM = 2,
        ROOT = 5
    };
    struct NNode
    {
        QString name;
        NNodeKind kind = NNodeKind::EMPTY;
        quint32 left = 0;
        quint32 right = 0;
        quint32 child = 0;
        quint64 modified = 0;
        quint32 firstSector = 0;
        quint64 size = 0;
    };
    using NExtents = std::vector<NExtent>;

    void ReadHeader();
    void ReadNodes();
    [[nodiscard]] QByteArray ReadChain(quint32 firstSector) const;
    [[nodiscard]] NExtents GetExtents(const NNode& node) const;
    // The parts of the file with the sectors of a chain, up to size bytes
    [[nodiscard]] static NExtents FollowChain(const std::vector<quint32>& table, quint32 firstSector, quint64 size, quint64 sectorSize, const std::function<quint64(quint32)>& getOffset);
    // Adds the nodes of a folder, which are stored as a binary tree.
    void AddTree(quint32 firstNode, const QString& prefix, int depth);
    void AddNode(const NNode& node, const QString& prefix, int depth);

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader;
    quint64 sectorSize = 0;
    quint64 smallSectorSize = 0;
    quint32 maxSmallSize = 0; // smaller streams are in small sectors
    std::vector<quint32> sectorTable;
    std::vector<quint32> smallSectorTable;
    std::vector<quint64> smallSectorParts; // where the sectors are that hold the small sectors
    std::vector<NNode> nodes;
    std::vector<bool> isVisited;
    quint32 directorySector = 0;
    quint32 smallTableSector = 0;
};

}
