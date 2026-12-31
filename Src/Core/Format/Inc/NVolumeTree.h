#pragma once

#include <QHash>

#include "NPackedReader.h"

namespace NoAdZip
{

// The files of a file system, which stores them by number and their names in another place.
class NVolumeTree final
{
public:
    struct NNode
    {
        NArchiveEntry entry; // the path comes later
        NPackedReader::NOpenStream open;
    };

    // Adds the node if it is not there yet.
    [[nodiscard]] NNode& GetNode(quint64 id);
    [[nodiscard]] bool HasNode(quint64 id) const;
    // A file can have several names. Throws TOO_LARGE if there are too many.
    void AddName(quint64 parentId, quint64 id, const QString& name);
    // Lists everything below a directory. Names without a node are left out. prefix: comes before each path
    void AddTo(NPackedReader& reader, quint64 rootId, const QString& prefix = {});

private:
    struct NName
    {
        quint64 id;
        QString name;
    };

    void AddDirectory(NPackedReader& reader, quint64 id, const QString& path, int depth);

    QHash<quint64, NNode> nodes;
    QHash<quint64, std::vector<NName>> names; // by the directory that they are in
    QHash<quint64, qsizetype> added;          // the entry of each file and directory that was listed
    size_t nameCount = 0;
};

}
