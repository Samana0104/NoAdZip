#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// A part of a file in a file system that can pack its files
struct NFilePiece
{
    quint64 size = 0;              // in the file
    std::optional<quint64> offset; // where it is stored without packing
    bool isPacked = false;         // has to be unpacked. Without this and without an offset it is a hole, which is zero.
};

// Gives the pieces of a file one after another. Several threads unpack them.
class NPieceSource final
{
public:
    using NBlock = std::vector<quint8>;
    // Unpacks a piece. Called on several threads. Too short results get zeros at the end.
    using NLoad = std::function<NBlock(size_t index)>;

    NPieceSource() = delete;

    [[nodiscard]] static NSourcePtr Open(NFileReaderPtr file, std::vector<NFilePiece> pieces, NLoad load);
};

}
