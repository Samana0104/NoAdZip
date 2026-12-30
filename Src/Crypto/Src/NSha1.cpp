#include "NSha1.h"

#include <QtEndian>

namespace NoAdZip
{

void NSha1::Compress(NWords& words)
{
    constexpr size_t ROUNDS = 80;
    std::array<quint32, 5> v = this->state;
    for(size_t round = 0; round < ROUNDS; round++)
    {
        quint32& word = words[round % 16];
        if(round >= 16)
        {
            word = std::rotl(words[(round + 13) % 16] ^ words[(round + 8) % 16] ^ words[(round + 2) % 16] ^ word, 1);
        }
        quint32 mixed = 0;
        switch(round / 20)
        {
        case 0:
            mixed = ((v[1] & v[2]) | (~v[1] & v[3])) + 0x5A827999;
            break;
        case 1:
            mixed = (v[1] ^ v[2] ^ v[3]) + 0x6ED9EBA1;
            break;
        case 2:
            mixed = ((v[1] & v[2]) | (v[1] & v[3]) | (v[2] & v[3])) + 0x8F1BBCDC;
            break;
        default:
            mixed = (v[1] ^ v[2] ^ v[3]) + 0xCA62C1D6;
            break;
        }
        const quint32 next = std::rotl(v[0], 5) + mixed + v[4] + word;
        v = { next, v[0], std::rotl(v[1], 30), v[2], v[3] };
    }
    for(size_t index = 0; index < v.size(); index++)
    {
        this->state[index] += v[index];
    }
}

void NSha1::Update(const quint8* data, size_t size)
{
    while(size > 0)
    {
        const size_t pendingSize = static_cast<size_t>(this->totalSize % BLOCK_SIZE);
        const size_t count = std::min(size, BLOCK_SIZE - pendingSize);
        std::memcpy(this->pending.data() + pendingSize, data, count);
        this->totalSize += count;
        data += count;
        size -= count;
        if(pendingSize + count == BLOCK_SIZE)
        {
            NWords words;
            qFromBigEndian<quint32>(this->pending.data(), words.size(), words.data());
            Compress(words);
        }
    }
}

void NSha1::UpdateLikeRar(QByteArray& data)
{
    quint8* bytes = reinterpret_cast<quint8*>(data.data());
    const size_t size = static_cast<size_t>(data.size());
    const size_t head = std::min(size, (BLOCK_SIZE - static_cast<size_t>(this->totalSize % BLOCK_SIZE)) % BLOCK_SIZE);
    Update(bytes, head);
    size_t pos = head;
    while(size - pos >= BLOCK_SIZE)
    {
        NWords words;
        qFromBigEndian<quint32>(bytes + pos, words.size(), words.data());
        Compress(words);
        // Compress leaves its last words here. RAR stores them in the byte order of a PC, but not for a block
        // that starts its call.
        if(pos != 0)
        {
            qToLittleEndian<quint32>(words.data(), words.size(), bytes + pos);
        }
        this->totalSize += BLOCK_SIZE;
        pos += BLOCK_SIZE;
    }
    Update(bytes + pos, size - pos);
}

std::array<quint8, NSha1::HASH_SIZE> NSha1::GetHash() const
{
    NSha1 copy = *this;
    std::array<quint8, sizeof(quint64)> bitCount;
    qToBigEndian<quint64>(this->totalSize * 8, bitCount.data());
    const quint8 mark = 0x80;
    copy.Update(&mark, sizeof(mark));
    const quint8 zero = 0;
    while(copy.totalSize % BLOCK_SIZE != BLOCK_SIZE - bitCount.size())
    {
        copy.Update(&zero, sizeof(zero));
    }
    copy.Update(bitCount.data(), bitCount.size());
    std::array<quint8, HASH_SIZE> hash;
    qToBigEndian<quint32>(copy.state.data(), copy.state.size(), hash.data());
    return hash;
}

}
