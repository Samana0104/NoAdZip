#include "NDiscPadding.h"

#include <QtEndian>

namespace NoAdZip
{

NDiscPadding::NDiscPadding(const NSeed& seed)
{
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
    for(size_t count = 0; count < START_MOVES; count++)
    {
        MoveState();
    }
}

std::optional<NDiscPadding::NSeed> NDiscPadding::FindSeed(std::span<const quint8, STATE_SIZE> data, size_t offset)
{
    // The data starts in the middle of a state and ends in the next one.
    const size_t start = offset / sizeof(quint32);
    NState state{};
    for(size_t index = 0; index < STATE_COUNT; index++)
    {
        state[(start + index) % STATE_COUNT] = qFromBigEndian<quint32>(data.data() + index * sizeof(quint32));
    }
    MoveBack(state, start % STATE_COUNT);
    for(size_t count = 0; count < start / STATE_COUNT + START_MOVES; count++)
    {
        MoveBack(state, STATE_COUNT);
    }

    // Two bits are there twice, which sorts out nearly all other data.
    const bool canBe = std::ranges::all_of(state, [](quint32 value)
                                           {
                                               return (value >> 22 & 3) == (value >> 24 & 3);
                                           });
    std::optional<NSeed> result;
    if(canBe)
    {
        // Two other bits are lost, but they went into a later number.
        constexpr size_t NEXT = SEED_COUNT - 1;
        NSeed seed{};
        for(size_t index = 0; index < SEED_COUNT; index++)
        {
            const quint32 lost = index > 0 ? (state[index + NEXT] ^ state[index + NEXT - 1]) >> 7 & 3 : 0;
            seed[index] = (state[index] & 0xFF00FFFF) | (state[index] & 0x003F0000) << 2 | lost << 16;
        }
        NDiscPadding padding(seed);
        padding.Skip(offset);
        std::array<quint8, STATE_SIZE> made{};
        padding.Read(made);
        if(std::ranges::equal(made, data))
        {
            result = seed;
        }
    }
    return result;
}

void NDiscPadding::MoveBack(NState& state, size_t count)
{
    for(size_t index = count; index > LAG; index--)
    {
        state[index - 1] ^= state[index - 1 - LAG];
    }
    for(size_t index = std::min(count, LAG); index > 0; index--)
    {
        state[index - 1] ^= state[index - 1 + STATE_COUNT - LAG];
    }
}

void NDiscPadding::MoveState()
{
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
