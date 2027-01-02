#include "NXChaCha20.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint32, 4> START_WORDS{ 0x61707865, 0x3320646E, 0x79622D32, 0x6B206574 };
constexpr size_t KEY_START = 4;
constexpr size_t COUNTER_START = 12;
constexpr size_t NONCE_START = 14;

}

NXChaCha20::NXChaCha20(const QByteArray& key, const QByteArray& nonce)
{
    if(key.size() != KEY_SIZE || nonce.size() != NONCE_SIZE)
    {
        ThrowDamaged();
    }
    std::ranges::copy(START_WORDS, this->state.begin());
    NByteParser keyParser(key);
    NByteParser nonceParser(nonce);
    for(size_t index = KEY_START; index < COUNTER_START; index++)
    {
        this->state[index] = keyParser.ReadLe32();
    }
    for(size_t index = COUNTER_START; index < WORD_COUNT; index++)
    {
        this->state[index] = nonceParser.ReadLe32();
    }
    // The first 16 bytes of the nonce make another key. The rest is the nonce of normal ChaCha20.
    NLanes lanes{};
    for(size_t index = 0; index < WORD_COUNT; index++)
    {
        lanes[index][0] = this->state[index];
    }
    Mix(lanes);
    for(size_t index = 0; index < KEY_START; index++)
    {
        this->state[KEY_START + index] = lanes[index][0];
        this->state[KEY_START + KEY_START + index] = lanes[COUNTER_START + index][0];
    }
    this->state[COUNTER_START] = 0;
    this->state[COUNTER_START + 1] = 0;
    this->state[NONCE_START] = nonceParser.ReadLe32();
    this->state[NONCE_START + 1] = nonceParser.ReadLe32();
}

void NXChaCha20::Mix(NLanes& lanes)
{
    constexpr int DOUBLE_ROUNDS = 10;
    const auto mix = [&lanes](size_t first, size_t second, size_t third, size_t fourth)
    {
        for(size_t lane = 0; lane < LANE_COUNT; lane++)
        {
            quint32 a = lanes[first][lane];
            quint32 b = lanes[second][lane];
            quint32 c = lanes[third][lane];
            quint32 d = lanes[fourth][lane];
            a += b;
            d = std::rotl(d ^ a, 16);
            c += d;
            b = std::rotl(b ^ c, 12);
            a += b;
            d = std::rotl(d ^ a, 8);
            c += d;
            b = std::rotl(b ^ c, 7);
            lanes[first][lane] = a;
            lanes[second][lane] = b;
            lanes[third][lane] = c;
            lanes[fourth][lane] = d;
        }
    };
    for(int round = 0; round < DOUBLE_ROUNDS; round++)
    {
        mix(0, 4, 8, 12);
        mix(1, 5, 9, 13);
        mix(2, 6, 10, 14);
        mix(3, 7, 11, 15);
        mix(0, 5, 10, 15);
        mix(1, 6, 11, 12);
        mix(2, 7, 8, 13);
        mix(3, 4, 9, 14);
    }
}

void NXChaCha20::MakeKeyStream()
{
    constexpr unsigned WORD_BITS = 32;
    const quint64 counter = this->state[COUNTER_START] | quint64{ this->state[COUNTER_START + 1] } << WORD_BITS;
    NLanes start{};
    for(size_t index = 0; index < WORD_COUNT; index++)
    {
        start[index].fill(this->state[index]);
    }
    for(size_t lane = 0; lane < LANE_COUNT; lane++)
    {
        start[COUNTER_START][lane] = static_cast<quint32>(counter + lane);
        start[COUNTER_START + 1][lane] = static_cast<quint32>((counter + lane) >> WORD_BITS);
    }
    NLanes lanes = start;
    Mix(lanes);
    for(size_t lane = 0; lane < LANE_COUNT; lane++)
    {
        for(size_t index = 0; index < WORD_COUNT; index++)
        {
            qToLittleEndian(lanes[index][lane] + start[index][lane], this->keyStream.data() + lane * BLOCK_SIZE + index * sizeof(quint32));
        }
    }
    this->state[COUNTER_START] = static_cast<quint32>(counter + LANE_COUNT);
    this->state[COUNTER_START + 1] = static_cast<quint32>((counter + LANE_COUNT) >> WORD_BITS);
    this->keyPos = 0;
}

void NXChaCha20::Apply(std::span<quint8> data)
{
    while(!data.empty())
    {
        if(this->keyPos == this->keyStream.size())
        {
            MakeKeyStream();
        }
        const size_t count = std::min(data.size(), this->keyStream.size() - this->keyPos);
        for(size_t index = 0; index < count; index++)
        {
            data[index] ^= this->keyStream[this->keyPos + index];
        }
        this->keyPos += count;
        data = data.subspan(count);
    }
}

}
