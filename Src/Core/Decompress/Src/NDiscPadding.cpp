#include "NDiscPadding.h"

namespace NoAdZip
{

NDiscPadding::NDiscPadding(const std::array<quint32, SEED_COUNT>& seed)
{
    constexpr int START_MOVES = 4;
    std::ranges::copy(seed, this->state.begin());
    for(size_t index = SEED_COUNT; index < STATE_COUNT; index++)
    {
        this->state[index] = this->state[index - SEED_COUNT] << 23 ^ this->state[index - SEED_COUNT + 1] >> 9 ^ this->state[index - 1];
    }
    // The console shifts the second byte by two bits more than the others.
    for(quint32& value : this->state)
    {
        value = (value & 0xFF00FFFF) | (value >> 2 & 0x00FF0000);
    }
    for(int count = 0; count < START_MOVES; count++)
    {
        MoveState();
    }
}

void NDiscPadding::MoveState()
{
    constexpr size_t LAG = 32;
    for(size_t index = 0; index < LAG; index++)
    {
        this->state[index] ^= this->state[index + STATE_COUNT - LAG];
    }
    for(size_t index = LAG; index < STATE_COUNT; index++)
    {
        this->state[index] ^= this->state[index - LAG];
    }
}

void NDiscPadding::Skip(size_t size)
{
    constexpr size_t STATE_SIZE = STATE_COUNT * sizeof(quint32);
    this->position += size;
    while(this->position >= STATE_SIZE)
    {
        MoveState();
        this->position -= STATE_SIZE;
    }
}

void NDiscPadding::Read(std::span<quint8> out)
{
    for(quint8& value : out)
    {
        const size_t shift = 24 - this->position % sizeof(quint32) * 8;
        value = static_cast<quint8>(this->state[this->position / sizeof(quint32)] >> shift);
        Skip(1);
    }
}

}
