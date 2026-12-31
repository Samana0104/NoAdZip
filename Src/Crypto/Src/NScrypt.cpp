#include "NScrypt.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NKeyMaker.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_WORDS = 16; // 64 bytes

using NChunk = std::array<quint32, CHUNK_WORDS>;

void MixQuarter(NChunk& state, size_t a, size_t b, size_t c, size_t d)
{
    state[b] ^= std::rotl(state[a] + state[d], 7);
    state[c] ^= std::rotl(state[b] + state[a], 9);
    state[d] ^= std::rotl(state[c] + state[b], 13);
    state[a] ^= std::rotl(state[d] + state[c], 18);
}

// Salsa20/8
void MixChunk(NChunk& chunk)
{
    constexpr int DOUBLE_ROUNDS = 4;
    NChunk state = chunk;
    for(int round = 0; round < DOUBLE_ROUNDS; round++)
    {
        MixQuarter(state, 0, 4, 8, 12);
        MixQuarter(state, 5, 9, 13, 1);
        MixQuarter(state, 10, 14, 2, 6);
        MixQuarter(state, 15, 3, 7, 11);
        MixQuarter(state, 0, 1, 2, 3);
        MixQuarter(state, 5, 6, 7, 4);
        MixQuarter(state, 10, 11, 8, 9);
        MixQuarter(state, 15, 12, 13, 14);
    }
    for(size_t index = 0; index < CHUNK_WORDS; index++)
    {
        chunk[index] += state[index];
    }
}

// Mixes all chunks, and puts the ones at even places before the others. next: as large as chunks
void MixChunks(std::vector<NChunk>& chunks, std::vector<NChunk>& next)
{
    NChunk last = chunks.back();
    for(size_t index = 0; index < chunks.size(); index++)
    {
        for(size_t word = 0; word < CHUNK_WORDS; word++)
        {
            last[word] ^= chunks[index][word];
        }
        MixChunk(last);
        next[index / 2 + (index % 2) * chunks.size() / 2] = last;
    }
    std::swap(chunks, next);
}

}

QByteArray NScrypt::MakeKey(const QByteArray& password, const QByteArray& salt, size_t rounds, size_t blockCount, qsizetype size)
{
    Q_ASSERT(std::has_single_bit(rounds));
    std::vector<NChunk> chunks(blockCount * 2);
    std::vector<NChunk> next(chunks.size());
    const qsizetype byteCount = static_cast<qsizetype>(chunks.size() * sizeof(NChunk));
    QByteArray bytes = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha256, password, salt, 1, byteCount);
    qFromLittleEndian<quint32>(bytes.constData(), byteCount / static_cast<qsizetype>(sizeof(quint32)), chunks.front().data());

    std::vector<NChunk> kept;
    kept.reserve(rounds * chunks.size());
    for(size_t round = 0; round < rounds; round++)
    {
        kept.insert(kept.end(), chunks.begin(), chunks.end());
        MixChunks(chunks, next);
    }
    for(size_t round = 0; round < rounds; round++)
    {
        const size_t chosen = chunks[chunks.size() - 1][0] & (rounds - 1);
        const NChunk* const old = kept.data() + chosen * chunks.size();
        for(size_t index = 0; index < chunks.size(); index++)
        {
            for(size_t word = 0; word < CHUNK_WORDS; word++)
            {
                chunks[index][word] ^= old[index][word];
            }
        }
        MixChunks(chunks, next);
    }
    qToLittleEndian<quint32>(chunks.front().data(), byteCount / static_cast<qsizetype>(sizeof(quint32)), bytes.data());
    const QByteArray key = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha256, password, bytes, 1, size);
    return key;
}

}
