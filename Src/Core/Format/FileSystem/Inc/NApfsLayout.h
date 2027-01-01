#pragma once

#include "NApfsTree.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a container of APFS with one volume.
class NApfsLayout final
{
public:
    // size: of the container. It gets larger if the files need more, and 0 is as small as possible.
    NApfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    using NBytes = NApfsObject::NBytes;

    // Where the parts are that come before the volume, in blocks
    struct NPlaces
    {
        quint64 total = 0; // of the container
        quint64 chunkCount = 0;
        quint64 chunkListCount = 0;
        quint64 managerSize = 0; // of the space manager
        quint64 checkpoints = 0; // the maps and headers of the checkpoints
        quint64 checkpointCount = 0;
        quint64 data = 0; // the objects of the checkpoints
        quint64 dataCount = 0;
        quint64 poolMaps = 0; // the bitmaps of the pool, several times
        quint64 poolMapSize = 0;
        quint64 pool = 0; // the lists of chunks, and the bitmaps of all blocks
        quint64 poolCount = 0;
        quint64 volume = 0;
    };
    // An entry of the tree with the files. They are sorted by all of this.
    struct NFileRecord
    {
        quint64 id = 0;
        quint8 kind = 0;
        quint64 number = 0;
        QByteArray name;
        NApfsTree::NRecord record;
    };
    // Something that belongs to the volume, in the order of the blocks
    struct NPart
    {
        NBytes block;
        const NPackItem* item = nullptr; // nullptr for the block
    };
    enum NNumber : quint64
    {
        PARENT_OF_ROOT = 1,
        ROOT = 2,
        PRIVATE_FOLDER = 3,
        FIRST_FILE = 16
    };
    // The numbers of the objects that every container has
    enum NObjectId : quint64
    {
        CONTAINER_ID = 1,
        MANAGER_ID = 1024,
        REAPER_ID = 1025,
        POOL_QUEUE_ID = 1026,
        MAIN_QUEUE_ID = 1027,
        VOLUME_ID = 1028,
        FIRST_ID = 1029
    };

    void MakeVolume(quint64 start);
    void AddFile(const NPackNode& node, quint64 number, quint64 parent);
    void AddFolder(quint64 number, quint64 parent, const QByteArray& name, quint64 childCount, quint64 time);
    void AddName(quint64 parent, quint64 number, const QByteArray& name, quint16 kind, quint64 time);
    void AddNode(quint64 number, quint64 parent, const QByteArray& name, quint16 mode, quint32 count, quint64 time, std::optional<quint64> size);
    void AddRecord(quint64 id, quint8 kind, const NBytes& keyRest, const NBytes& value, quint64 number = 0, const QByteArray& name = {});
    [[nodiscard]] quint64 AddTree(std::vector<NApfsTree::NRecord> records, quint32 content);
    // Returns the block of the map
    [[nodiscard]] quint64 AddObjectMap(const std::vector<std::pair<quint64, quint64>>& objects, bool isOfContainer);
    [[nodiscard]] NBytes MakeVolumeHeader(quint64 objectMap, quint64 extentTree, quint64 snapshotTree, quint64 blockCount) const;

    void Measure(quint64 volumeSize);
    void MakeLayout();
    void AddPool();
    [[nodiscard]] NBytes MakeManager() const;
    [[nodiscard]] static NBytes MakeQueue(quint64 id);
    [[nodiscard]] static NBytes MakeReaper();
    [[nodiscard]] NBytes MakeCheckpointMap() const;
    [[nodiscard]] NBytes MakeContainerHeader() const;
    [[nodiscard]] quint64 GetPoolQueueLimit() const;
    [[nodiscard]] quint64 GetMainQueueLimit() const;

    [[nodiscard]] static quint32 GetNameHash(const QByteArray& name);
    [[nodiscard]] static quint64 GetBlockCount(quint64 size);

    NPackTree tree;
    QByteArray volumeName;
    quint64 wantedSize; // of the container
    quint64 now;
    QByteArray containerId;
    QByteArray volumeId;
    std::vector<NFileRecord> records;
    std::vector<NApfsTree::NRecord> extents;
    std::vector<NPart> parts;
    quint64 nextBlock = 0;
    quint64 nextId = FIRST_ID;
    quint64 containerMap = 0;
    NPlaces places;
    NPackLayout layout;
};

}
