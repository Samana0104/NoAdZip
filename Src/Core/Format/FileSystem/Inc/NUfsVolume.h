#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NRunSource.h"
#include "NVolume.h"

namespace NoAdZip
{

// UFS 1 and 2, the file systems of BSD, Solaris, and some game consoles
class NUfsVolume final : public NVolume
{
public:
    explicit NUfsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NInode
    {
        quint32 mode = 0;
        quint32 linkCount = 0;
        quint64 size = 0;
        qint64 seconds = 0;
        QByteArray addresses; // or the target of a short link
    };

    // Where the superblock is and how its numbers are stored
    struct NSuper
    {
        quint64 offset = 0;
        bool isBigEndian = false;
        bool isVersion2 = false;
    };

    [[nodiscard]] static std::optional<NSuper> FindSuper(const NFileReader& file);
    [[nodiscard]] quint32 Read32(const QByteArray& data, quint64 position) const;
    [[nodiscard]] quint64 Read64(const QByteArray& data, quint64 position) const;
    [[nodiscard]] quint64 ReadAddress(const QByteArray& data, quint64 index) const;
    [[nodiscard]] NInode ReadInode(quint64 number) const;
    [[nodiscard]] std::vector<NDataRun> ReadRuns(const NInode& inode) const;
    void AddBlocks(std::vector<NDataRun>& runs, quint64& left, quint64 address, int level) const;
    void AddRun(std::vector<NDataRun>& runs, quint64& left, quint64 address, quint64 size) const;

    NFileReaderPtr file;
    NSuper super;
    quint64 blockSize = 0;
    quint64 fragmentSize = 0;
    quint64 groupCount = 0;
    quint64 groupFragments = 0;
    quint64 groupInodes = 0;
    quint64 inodeStart = 0; // fragments from the start of a group
    quint64 maxShortLink = 0;
    quint32 groupStep = 0; // version 1 puts the start of each group at another place
    quint32 groupMask = 0;
    bool hasShortNames = false; // names have one byte for their length and one for the type
};

}
