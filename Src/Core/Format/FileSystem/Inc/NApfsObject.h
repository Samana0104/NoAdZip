#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The blocks of an APFS container. Almost all of them start with the same header, which has a checksum.
class NApfsObject final
{
public:
    NApfsObject() = delete;

    using NBytes = std::vector<quint8>;

    static constexpr quint64 BLOCK_SIZE = 4096; // that new containers use
    static constexpr quint64 HEADER_SIZE = 32;
    static constexpr quint64 TRANSACTION = 1; // the only one of a new container

    // What is in the block
    static constexpr quint32 CONTAINER = 0x1;
    static constexpr quint32 TREE_ROOT = 0x2;
    static constexpr quint32 TREE_NODE = 0x3;
    static constexpr quint32 SPACE_MANAGER = 0x5;
    static constexpr quint32 CHUNK_LIST = 0x7;
    static constexpr quint32 FREE_QUEUE = 0x9;
    static constexpr quint32 OBJECT_MAP = 0xB;
    static constexpr quint32 CHECKPOINT_MAP = 0xC;
    static constexpr quint32 VOLUME = 0xD;
    static constexpr quint32 FILE_TREE = 0xE;
    static constexpr quint32 EXTENT_TREE = 0xF;
    static constexpr quint32 SNAPSHOT_TREE = 0x10;
    static constexpr quint32 REAPER = 0x11;
    // How others find the block: through an object map, by its place, or through the list of the checkpoint
    static constexpr quint32 VIRTUAL = 0;
    static constexpr quint32 PHYSICAL = 0x40000000;
    static constexpr quint32 EPHEMERAL = 0x80000000;

    // The checksum at the start of the block: Fletcher's, over 32 bit words
    [[nodiscard]] static bool HasGoodChecksum(const QByteArray& block);
    // Puts the header in front of the content, and fills the last block with zeros.
    [[nodiscard]] static NBytes Make(quint64 id, quint32 type, quint32 subtype, const NBytes& content);

private:
    [[nodiscard]] static quint64 GetChecksum(std::span<const quint8> data);
};

}
