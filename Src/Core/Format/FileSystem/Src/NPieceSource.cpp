#include "NPieceSource.h"

#include "NArchiveError.h"
#include "NBlockSource.h"
#include "NRunSource.h"

namespace NoAdZip
{

NSourcePtr NPieceSource::Open(NFileReaderPtr file, std::vector<NFilePiece> pieces, NLoad load)
{
    constexpr quint64 MAX_STEP = 1024 * 1024;
    NSourcePtr source;
    if(std::ranges::none_of(pieces, &NFilePiece::isPacked))
    {
        std::vector<NDataRun> runs;
        for(const NFilePiece& piece : pieces)
        {
            runs.push_back({ piece.offset, piece.size });
        }
        source = std::make_unique<NRunSource>(std::move(file), std::move(runs));
        return source;
    }

    struct NState
    {
        NFileReaderPtr file;
        std::vector<NFilePiece> pieces;
        NLoad load;
        size_t index = 0;
        quint64 position = 0; // in the piece
    };
    const auto state = std::make_shared<NState>(NState{ std::move(file), std::move(pieces), std::move(load) });
    const auto next = [state]() -> NBlockSource::NWork
    {
        while(state->index < state->pieces.size() && state->position == state->pieces[state->index].size)
        {
            state->index++;
            state->position = 0;
        }
        if(state->index == state->pieces.size())
        {
            return {};
        }
        const NFilePiece piece = state->pieces[state->index];
        const quint64 position = state->position;
        const size_t index = state->index;
        const quint64 left = piece.size - position;
        const size_t size = static_cast<size_t>(piece.isPacked || left < MAX_STEP ? left : MAX_STEP);
        state->position += size;
        return [state, piece, position, index, size]
        {
            auto block = std::make_shared<NBlock>();
            if(piece.isPacked)
            {
                *block = state->load(index);
                block->resize(size);
            }
            else
            {
                block->resize(size);
                if(piece.offset && state->file->ReadAt(*piece.offset + position, block->data(), size) != size)
                {
                    ThrowDamaged();
                }
            }
            return [block]
            {
                return std::move(*block);
            };
        };
    };
    source = std::make_unique<NBlockSource>(MAX_STEP, next);
    return source;
}

}
