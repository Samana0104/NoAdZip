#include "NBlake2spChecksum.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr std::array<quint32, 8> START_STATE{ 0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };

constexpr std::array<std::array<quint8, 16>, 10> WORD_ORDER{ {
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
    { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
    { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
    { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
    { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
    { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
    { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
    { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
    { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 },
} };

inline void Mix(std::array<quint32, 16>& v, size_t a, size_t b, size_t c, size_t d, quint32 x, quint32 y)
{
    v[a] += v[b] + x;
    v[d] = std::rotr(v[d] ^ v[a], 16);
    v[c] += v[d];
    v[b] = std::rotr(v[b] ^ v[c], 12);
    v[a] += v[b] + y;
    v[d] = std::rotr(v[d] ^ v[a], 8);
    v[c] += v[d];
    v[b] = std::rotr(v[b] ^ v[c], 7);
}

}

NBlake2spChecksum::NNode::NNode(quint32 index, quint32 depth, bool isLast)
    : state(START_STATE)
    , isLast(isLast)
{
    constexpr quint32 TREE_DEPTH = 2;
    constexpr quint32 INNER_SIZE = 32;
    this->state[0] ^= static_cast<quint32>(HASH_SIZE) | static_cast<quint32>(LEAF_COUNT) << 16 | TREE_DEPTH << 24;
    this->state[2] ^= index;
    this->state[3] ^= depth << 16 | INNER_SIZE << 24;
}

void NBlake2spChecksum::NNode::Compress(const quint8* block, bool isFinal)
{
    std::array<quint32, 16> words;
    qFromLittleEndian<quint32>(block, words.size(), words.data());
    std::array<quint32, 16> v;
    std::ranges::copy(this->state, v.begin());
    std::ranges::copy(START_STATE, v.begin() + this->state.size());
    v[12] ^= static_cast<quint32>(this->totalSize);
    v[13] ^= static_cast<quint32>(this->totalSize >> 32);
    v[14] ^= isFinal ? 0xFFFFFFFF : 0;
    v[15] ^= isFinal && this->isLast ? 0xFFFFFFFF : 0;
    for(const std::array<quint8, 16>& order : WORD_ORDER)
    {
        Mix(v, 0, 4, 8, 12, words[order[0]], words[order[1]]);
        Mix(v, 1, 5, 9, 13, words[order[2]], words[order[3]]);
        Mix(v, 2, 6, 10, 14, words[order[4]], words[order[5]]);
        Mix(v, 3, 7, 11, 15, words[order[6]], words[order[7]]);
        Mix(v, 0, 5, 10, 15, words[order[8]], words[order[9]]);
        Mix(v, 1, 6, 11, 12, words[order[10]], words[order[11]]);
        Mix(v, 2, 7, 8, 13, words[order[12]], words[order[13]]);
        Mix(v, 3, 4, 9, 14, words[order[14]], words[order[15]]);
    }
    for(size_t index = 0; index < this->state.size(); index++)
    {
        this->state[index] ^= v[index] ^ v[index + this->state.size()];
    }
}

void NBlake2spChecksum::NNode::Update(const quint8* data, size_t size)
{
    while(size > 0)
    {
        if(this->pendingSize == BLOCK_SIZE)
        {
            this->totalSize += BLOCK_SIZE;
            Compress(this->pending.data(), false);
            this->pendingSize = 0;
        }
        const size_t count = std::min(size, BLOCK_SIZE - this->pendingSize);
        std::memcpy(this->pending.data() + this->pendingSize, data, count);
        this->pendingSize += count;
        data += count;
        size -= count;
    }
}

std::array<quint8, NBlake2spChecksum::HASH_SIZE> NBlake2spChecksum::NNode::Finish()
{
    std::fill(this->pending.begin() + static_cast<ptrdiff_t>(this->pendingSize), this->pending.end(), quint8{ 0 });
    this->totalSize += this->pendingSize;
    Compress(this->pending.data(), true);
    std::array<quint8, HASH_SIZE> hash;
    qToLittleEndian<quint32>(this->state.data(), this->state.size(), hash.data());
    return hash;
}

NBlake2spChecksum::NBlake2spChecksum(QByteArray expected)
    : expected(std::move(expected))
{
    for(quint32 index = 0; index < LEAF_COUNT; index++)
    {
        this->leaves.emplace_back(index, 0, index == LEAF_COUNT - 1);
    }
}

void NBlake2spChecksum::Update(const quint8* data, size_t size)
{
    while(size > 0)
    {
        const size_t blockPos = static_cast<size_t>(this->position % BLOCK_SIZE);
        const size_t count = std::min(size, BLOCK_SIZE - blockPos);
        this->leaves[this->position / BLOCK_SIZE % LEAF_COUNT].Update(data, count);
        this->position += count;
        data += count;
        size -= count;
    }
}

QByteArray NBlake2spChecksum::GetHash() const
{
    NNode root(0, 1, true);
    for(NNode leaf : this->leaves)
    {
        const std::array<quint8, HASH_SIZE> hash = leaf.Finish();
        root.Update(hash.data(), hash.size());
    }
    const std::array<quint8, HASH_SIZE> hash = root.Finish();
    return QByteArray(reinterpret_cast<const char*>(hash.data()), static_cast<qsizetype>(hash.size()));
}

bool NBlake2spChecksum::IsMatch() const
{
    return GetHash() == this->expected;
}

}
