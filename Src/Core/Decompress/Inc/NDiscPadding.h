#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Makes the random numbers that fill the empty parts of GameCube and Wii discs. RVZ images only keep their seed.
class NDiscPadding final
{
public:
    static constexpr size_t SEED_COUNT = 17;

    explicit NDiscPadding(const std::array<quint32, SEED_COUNT>& seed);

    void Skip(size_t size);
    void Read(std::span<quint8> out);

private:
    static constexpr size_t STATE_COUNT = 521;

    void MoveState();

    std::array<quint32, STATE_COUNT> state{};
    size_t position = 0; // in bytes
};

}
