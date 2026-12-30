#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// A piece of a sparse file. The parts of the file between the pieces are zero and not stored.
struct NSparsePiece
{
    quint64 offset = 0; // in the file
    quint64 size = 0;
};

// Fills the holes of a sparse file with zeros.
class NSparseSource final : public NByteSource
{
public:
    // pieces must be sorted and must not overlap, otherwise Read throws DAMAGED.
    NSparseSource(NByteSource& source, std::span<const NSparsePiece> pieces, quint64 fileSize);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NByteSource& source;
    std::span<const NSparsePiece> pieces;
    quint64 fileSize;
    quint64 position = 0;
    size_t index = 0;
};

}
