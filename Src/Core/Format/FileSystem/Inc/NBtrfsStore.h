#pragma once

#include <QCache>

#include "NFileReader.h"

namespace NoAdZip
{

// The chunks and the trees of Btrfs. Safe to use from several threads.
class NBtrfsStore final
{
public:
    struct NKey
    {
        quint64 id = 0;
        quint8 type = 0;
        quint64 offset = 0;

        [[nodiscard]] auto operator<=>(const NKey& other) const = default;
    };
    // The place of the first node of a tree
    struct NRoot
    {
        quint64 address = 0;
        int level = 0;
    };
    using NVisit = std::function<void(const NKey& key, const QByteArray& data)>;

    explicit NBtrfsStore(NFileReaderPtr file);

    [[nodiscard]] const NFileReaderPtr& GetFile() const;
    // Calls visit for all items from first to last.
    void Search(const NRoot& root, const NKey& first, const NKey& last, const NVisit& visit) const;
    // Returns an empty array if there is no such item.
    [[nodiscard]] QByteArray Find(const NRoot& root, const NKey& key) const;
    // Finds the tree of a subvolume, or another tree that is listed in the main tree.
    [[nodiscard]] std::optional<NRoot> FindRoot(quint64 id) const;
    // Whether a subvolume is in a directory of another one. In a snapshot of the other one it is only an empty directory.
    [[nodiscard]] bool IsChildRoot(quint64 parentId, quint64 id) const;
    // Turns an address of the file system into a position in the image.
    [[nodiscard]] quint64 GetOffset(quint64 address, quint64 size) const;
    [[nodiscard]] quint64 GetSectorSize() const;

private:
    struct NChunk
    {
        quint64 size = 0;
        std::vector<quint64> offsets; // of its copies
        bool isReadable = false;
    };

    void AddChunk(quint64 address, const QByteArray& item);
    [[nodiscard]] std::pair<quint64, const NChunk*> FindChunk(quint64 address, quint64 size) const;
    [[nodiscard]] QByteArray ReadNode(const NRoot& place) const;
    [[nodiscard]] bool IsValidNode(const QByteArray& node, const NRoot& place) const;

    NFileReaderPtr file;
    std::map<quint64, NChunk> chunks; // by their address
    NRoot mainRoot;
    quint64 deviceId = 0;
    quint64 sectorSize = 0;
    quint64 nodeSize = 0;
    quint16 checksumType = 0;
    mutable std::mutex cacheMutex;
    mutable QCache<quint64, QByteArray> cache;
};

}
