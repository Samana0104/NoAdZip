#pragma once

#include "NByteBuilder.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with HFSX: HFS+ whose names care about upper and lower case, so that all files have a place.
class NHfsLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NHfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    struct NFork
    {
        quint64 size = 0;
        quint32 start = 0;
        quint32 blockCount = 0;
    };

    // Gives the next free blocks.
    [[nodiscard]] NFork Allocate(quint64 size);
    static void AddFork(NByteBuilder& builder, const NFork& fork);
    // As macOS stores names: letters and their accents one by one
    [[nodiscard]] static QString GetDiskName(const QString& name);
    [[nodiscard]] static quint32 GetId(const NPackNode& node);

    [[nodiscard]] QByteArray MakeCatalog(quint32 nodeSize) const;
    [[nodiscard]] std::vector<quint8> MakeRecord(const NPackNode& node) const;
    [[nodiscard]] QByteArray MakeBitmap(quint32 usedBlocks) const;
    [[nodiscard]] std::vector<quint8> MakeHeader(quint32 usedBlocks) const;

    NPackTree tree;
    QString volumeName;
    std::vector<NFork> forks; // by the index of the node
    NFork bitmap;
    NFork extents;
    NFork catalog;
    quint32 blockCount = 0;
    quint32 nextBlock = 0;
    quint32 now = 0;
    NPackLayout layout;
};

}
