#pragma once

#include <QHash>

#include "NByteParser.h"
#include "NFileReader.h"
#include "NVolume.h"

namespace NoAdZip
{

// F2FS, the file system of most Android phones
class NF2fsVolume final : public NVolume
{
public:
    explicit NF2fsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NInode
    {
        QByteArray block;
        quint32 mode = 0;
        quint32 linkCount = 0;
        quint64 size = 0;
        qint64 seconds = 0;
        bool hasInnerData = false;  // the data is in the inode
        bool hasInnerNames = false; // the directory is in the inode
        quint64 firstAddress = 0;   // the position of the list of blocks
        quint64 addressCount = 0;
        bool isPacked = false;
        quint8 method = 0;
        unsigned clusterShift = 0; // blocks in a packed piece
    };

    void ReadCheckpoint(quint64 checkpointBlock, quint32 extraBlocks);
    // Returns an empty array if the checkpoint at this place is not complete.
    [[nodiscard]] QByteArray ReadCheckpointPack(quint64 block) const;
    void ReadJournal(const QByteArray& journal);
    [[nodiscard]] QByteArray ReadNodeBlock(quint32 number) const;
    [[nodiscard]] NInode ReadInode(quint32 number) const;
    // The places of all blocks of a file. Some of them are special values.
    [[nodiscard]] std::vector<quint32> ReadAddresses(const NInode& inode) const;
    void AddNode(std::vector<quint32>& addresses, quint32 number, int level, size_t count, size_t perNode) const;
    [[nodiscard]] quint64 GetOffset(quint32 block) const;
    void AddNames(std::vector<NName>& names, const QByteArray& block, quint64 count, quint64 itemStart) const;
    [[nodiscard]] std::vector<quint8> UnpackCluster(const std::vector<quint32>& addresses, size_t first, const NInode& inode) const;

    NFileReaderPtr file;
    quint64 blockSize = 0;
    quint64 blockCount = 0;
    quint64 segmentBlocks = 0;
    quint64 tableBlock = 0; // where the table of nodes is
    quint64 tableBlocks = 0;
    quint32 root = 0;
    quint32 features = 0;
    QByteArray tableBits;            // which copy of each block of the table is the new one
    QHash<quint32, quint32> journal; // newer places of some nodes
};

}
