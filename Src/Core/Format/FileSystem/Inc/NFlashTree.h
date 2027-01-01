#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// The tree in which UBIFS keeps how much space is left in each erase block. Its numbers are packed to single bits.
class NFlashTree final
{
public:
    struct NGeometry
    {
        quint32 blockSize = 0;
        quint32 pageSize = 0;   // that is written at once
        quint32 firstBlock = 0; // of the tree
        quint32 dataBlocks = 0;
        quint32 maxDataBlocks = 0; // if the volume grows
        quint32 maxBlocks = 0;     // of the whole volume
    };
    struct NSpace
    {
        quint32 free = 0;
        quint32 dirty = 0;
        bool isIndex = false;
    };
    struct NPlace
    {
        quint32 block = 0;
        quint32 offset = 0;
    };

    static constexpr quint32 SAVED_COUNT = 256; // blocks that a large tree remembers

    explicit NFlashTree(const NGeometry& geometry);

    // How many blocks the tree needs. The geometry does not need the first block for this.
    [[nodiscard]] quint32 GetBlockCount() const;
    [[nodiscard]] bool IsLarge() const;

    // blocks: one after the other, for all that GetBlockCount said at the start
    void Build(std::span<const NSpace> spaces, quint32 dataStart, quint32 blockCount);
    [[nodiscard]] const std::vector<quint8>& GetBytes() const;
    [[nodiscard]] NPlace GetRoot() const;
    [[nodiscard]] NPlace GetEnd() const;
    [[nodiscard]] NPlace GetTable() const;
    [[nodiscard]] NPlace GetSaved() const;

private:
    class NBitWriter;

    void SetSizes(bool newIsLarge);
    [[nodiscard]] NPlace AddNode(std::vector<quint8> node);
    void EndBlock();

    NGeometry geometry;
    quint32 blockCount = 2;
    bool isLarge = false;
    int height = 1;
    unsigned spaceBits = 0;
    unsigned blockBits = 0;
    unsigned offsetBits = 0;
    unsigned sizeBits = 0;
    unsigned countBits = 0;
    unsigned numberBits = 0;
    size_t leafSize = 0;
    size_t nodeSize = 0;
    size_t tableSize = 0;
    size_t savedSize = 0;
    quint64 totalSize = 0;

    std::vector<quint8> bytes;
    std::vector<std::pair<quint32, quint32>> blockStates; // free and dirty bytes
    NPlace root;
    NPlace end;
    NPlace table;
    NPlace saved;
};

}
