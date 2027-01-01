#pragma once

#include <QHash>

#include "NFileReader.h"

namespace NoAdZip
{

// The tables of ReFS. All of them are trees of pages. Files point to clusters in containers, which can move on the disk.
class NRefsStore final
{
public:
    static constexpr size_t MAX_PARTS = 4; // clusters of a page

    using NPage = std::array<quint64, MAX_PARTS>; // the clusters

    struct NRow
    {
        QByteArray key;
        QByteArray value;
        NPage page{}; // where the row is, unless it is in the value of another row
        quint16 position = 0;
    };
    using NHandler = std::function<void(const NRow& row)>;

    explicit NRefsStore(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] const NFileReaderPtr& GetFile() const;
    [[nodiscard]] quint64 GetClusterSize() const;
    // Calls the handler for each row of the table of an object, such as a directory.
    void ReadTable(quint64 object, const NHandler& handler) const;
    // The same for a table that is in the value of a row
    void ReadSmallTable(const QByteArray& value, const NHandler& handler) const;
    // A row that was found before
    [[nodiscard]] QByteArray ReadValue(const NPage& page, quint16 position) const;

    // The place of a cluster in the image, and how many bytes follow it there
    struct NPlace
    {
        quint64 offset = 0;
        quint64 size = 0;
        quint64 next = 0; // the cluster after them
    };
    [[nodiscard]] NPlace FindCluster(quint64 cluster) const;

private:
    struct NContainer
    {
        quint64 cluster = 0;
        bool isPlain = false; // not packed
    };
    struct NObject
    {
        NPage page{};
        quint64 change = 0; // higher for the newer one
    };
    // State while a tree is read
    struct NWalk
    {
        const NHandler& handler;
        bool isMoved = true; // the pages are in containers
        QSet<quint64> pages; // to find loops
    };

    void ReadCheckpoint(quint64 cluster);
    void ReadContainers(const NPage& root);
    void ReadObjects(const NPage& root);
    [[nodiscard]] QByteArray ReadSuper() const;
    [[nodiscard]] NPage ReadPagePlace(const QByteArray& data, quint64 position) const;
    [[nodiscard]] QByteArray ReadPage(const NPage& page, bool isMoved) const;
    void ReadTree(const NPage& page, NWalk& walk, int depth) const;
    void ReadNode(const QByteArray& block, quint64 start, const NPage& page, NWalk& walk, int depth) const;
    [[nodiscard]] static NRow ReadRow(const QByteArray& block, quint64 start, quint16 position);
    [[nodiscard]] static quint64 FindNode(const QByteArray& block, quint64 table);

    NFileReaderPtr file;
    quint64 clusterSize = 0;
    quint64 clusterCount = 0;
    size_t partCount = 0;
    quint64 containerClusters = 0;
    QHash<quint64, NContainer> containers;
    QHash<quint64, NObject> objects;
};

}
