#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NRunSource.h"
#include "NVolume.h"

namespace NoAdZip
{

// XFS, versions 4 and 5
class NXfsVolume final : public NVolume
{
public:
    explicit NXfsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NInode
    {
        quint16 mode = 0;
        quint8 format = 0;
        quint32 linkCount = 0;
        qint64 seconds = 0;
        quint64 size = 0;
        quint64 extentCount = 0;
        bool isOnOtherDisk = false;
        QByteArray fork; // the list of extents, or the data itself
    };

    struct NExtentItem
    {
        quint64 position = 0; // in the file
        quint64 offset = 0;   // in the image
        quint64 size = 0;
        bool isWritten = false;
    };

    [[nodiscard]] NInode ReadInode(quint64 number) const;
    [[nodiscard]] std::vector<NExtentItem> ReadExtents(const NInode& inode) const;
    void AddExtents(std::vector<NExtentItem>& extents, NByteParser parser, quint64 count) const;
    void AddTree(std::vector<NExtentItem>& extents, quint64 block, int level) const;
    // blocks: the position of a block in the file system, in the form that XFS uses in pointers
    [[nodiscard]] quint64 GetOffset(quint64 block, quint64 count) const;
    void AddShortNames(std::vector<NName>& names, const NInode& inode) const;
    void AddBlockNames(std::vector<NName>& names, const QByteArray& block) const;

    NFileReaderPtr file;
    quint64 blockSize = 0;
    quint64 blockCount = 0;
    quint64 groupBlocks = 0;
    quint64 groupCount = 0;
    quint64 root = 0;
    quint64 inodeSize = 0;
    quint64 directoryBlockSize = 0;
    unsigned groupShift = 0; // bits of the block number in a group
    unsigned inodeShift = 0; // bits of the inode number in a block
    bool isVersion5 = false;
    bool hasFileTypes = false;
};

}
