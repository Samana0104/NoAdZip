#include "NAceCipherSource.h"

#include <QtEndian>

#include "NBlowfishTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HASH_WORDS = 5;
constexpr size_t HASH_BLOCK_WORDS = 16;

// SHA-0 of a single block. It is SHA-1 without the rotation in the message schedule.
std::array<quint32, HASH_WORDS> HashBlock(const std::array<quint32, HASH_BLOCK_WORDS>& block)
{
    constexpr size_t ROUNDS = 80;
    constexpr std::array<quint32, HASH_WORDS> START{ 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    std::array<quint32, ROUNDS> words{};
    std::ranges::copy(block, words.begin());
    std::array<quint32, HASH_WORDS> v = START;
    for(size_t round = 0; round < ROUNDS; round++)
    {
        if(round >= HASH_BLOCK_WORDS)
        {
            words[round] = words[round - 3] ^ words[round - 8] ^ words[round - 14] ^ words[round - 16];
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
        const quint32 next = std::rotl(v[0], 5) + mixed + v[4] + words[round];
        v = { next, v[0], std::rotl(v[1], 30), v[2], v[3] };
    }
    for(size_t index = 0; index < v.size(); index++)
    {
        v[index] += START[index];
    }
    return v;
}

}

NAceCipherSource::NAceCipherSource(NSourcePtr source, const QByteArray& password)
    : source(std::move(source))
    , buffer(BUFFER_SIZE)
{
    MakeKeys(password);
}

void NAceCipherSource::MakeKeys(const QByteArray& password)
{
    constexpr qsizetype MAX_PASSWORD = 50;
    constexpr char END_MARK = '\x80';
    const QByteArray used = password.first(std::min(password.size(), MAX_PASSWORD));
    std::array<quint32, HASH_BLOCK_WORDS> words{};
    QByteArray padded = used + END_MARK;
    padded.append(static_cast<qsizetype>(sizeof(words)) - padded.size(), '\0');
    qFromLittleEndian<quint32>(padded.constData(), words.size(), words.data());
    words.back() = static_cast<quint32>(used.size()) * 8;
    const std::array<quint32, HASH_WORDS> key = HashBlock(words);

    for(size_t index = 0; index < this->keys.size(); index++)
    {
        this->keys[index] = BLOWFISH_START_KEYS[index] ^ key[index % key.size()];
    }
    this->boxes = BLOWFISH_START_BOXES;
    NBlock mixed{};
    for(size_t index = 0; index < this->keys.size(); index += BLOCK_WORDS)
    {
        Encrypt(mixed);
        this->keys[index] = mixed[0];
        this->keys[index + 1] = mixed[1];
    }
    for(std::array<quint32, BLOWFISH_BOX_SIZE>& box : this->boxes)
    {
        for(size_t index = 0; index < box.size(); index += BLOCK_WORDS)
        {
            Encrypt(mixed);
            box[index] = mixed[0];
            box[index + 1] = mixed[1];
        }
    }
}

inline quint32 NAceCipherSource::Mix(quint32 value) const
{
    const quint32 high = this->boxes[0][value >> 24] + this->boxes[1][(value >> 16) & 0xFF];
    return (high ^ this->boxes[2][(value >> 8) & 0xFF]) + this->boxes[3][value & 0xFF];
}

void NAceCipherSource::Encrypt(NBlock& block) const
{
    for(size_t round = 0; round + 2 < this->keys.size(); round += 2)
    {
        block[0] ^= this->keys[round];
        block[1] ^= Mix(block[0]) ^ this->keys[round + 1];
        block[0] ^= Mix(block[1]);
    }
    block = { block[1] ^ this->keys[17], block[0] ^ this->keys[16] };
}

void NAceCipherSource::Decrypt(NBlock& block) const
{
    for(size_t round = this->keys.size() - 2; round > 0; round -= 2)
    {
        block[0] ^= this->keys[round + 1];
        block[1] ^= Mix(block[0]) ^ this->keys[round];
        block[0] ^= Mix(block[1]);
    }
    block = { block[1] ^ this->keys[0], block[0] ^ this->keys[1] };
}

void NAceCipherSource::Refill()
{
    // Data after the last whole block is dropped.
    this->readPos = 0;
    this->endPos = this->source->ReadFully(this->buffer.data(), this->buffer.size()) / BLOCK_SIZE * BLOCK_SIZE;
    for(size_t pos = 0; pos < this->endPos; pos += BLOCK_SIZE)
    {
        NBlock packed;
        qFromLittleEndian<quint32>(this->buffer.data() + pos, BLOCK_WORDS, packed.data());
        NBlock plain = packed;
        Decrypt(plain);
        plain[0] ^= this->previous[0];
        plain[1] ^= this->previous[1];
        this->previous = packed;
        qToLittleEndian<quint32>(plain.data(), BLOCK_WORDS, this->buffer.data() + pos);
    }
}

size_t NAceCipherSource::Read(quint8* out, size_t size)
{
    if(this->readPos == this->endPos)
    {
        Refill();
    }
    const size_t count = std::min(size, this->endPos - this->readPos);
    std::memcpy(out, this->buffer.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

}
