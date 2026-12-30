#include "NSparseSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NSparseSource::NSparseSource(NByteSource& source, std::span<const NSparsePiece> pieces, quint64 fileSize)
    : source(source)
    , pieces(pieces)
    , fileSize(fileSize)
{
}

size_t NSparseSource::Read(quint8* out, size_t size)
{
    while(this->index < this->pieces.size() && this->position - this->pieces[this->index].offset == this->pieces[this->index].size)
    {
        this->index++;
    }

    const bool hasPiece = this->index < this->pieces.size();
    const NSparsePiece piece = hasPiece ? this->pieces[this->index] : NSparsePiece{ this->fileSize, 0 };
    size_t count = 0;
    if(this->position < piece.offset)
    {
        count = static_cast<size_t>(std::min<quint64>(size, piece.offset - this->position));
        std::memset(out, 0, count);
    }
    else if(hasPiece)
    {
        const quint64 used = this->position - piece.offset;
        if(used > piece.size)
        {
            ThrowDamaged();
        }
        count = this->source.Read(out, static_cast<size_t>(std::min<quint64>(size, piece.size - used)));
        if(count == 0)
        {
            ThrowDamaged();
        }
    }
    this->position += count;
    return count;
}

}
