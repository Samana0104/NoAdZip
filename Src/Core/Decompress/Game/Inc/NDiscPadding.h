#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Makes the random numbers that fill the empty parts of GameCube and Wii discs. RVZ images only keep their seed.
class NDiscPadding final
{
    static constexpr size_t STATE_COUNT = 521;

public:
    static constexpr size_t STATE_SIZE = STATE_COUNT * sizeof(quint32); // in bytes
    static constexpr size_t SEED_COUNT = 17;
    using NSeed = std::array<quint32, SEED_COUNT>;

    explicit NDiscPadding(const NSeed& seed);

    // Finds the seed that data was made with, or nothing if it is something else. offset: where data starts in the padding, a multiple of 4
    [[nodiscard]] static std::optional<NSeed> FindSeed(std::span<const quint8, STATE_SIZE> data, size_t offset);

    void Skip(size_t size);
    void Read(std::span<quint8> out);

private:
    using NState = std::array<quint32, STATE_COUNT>;

    static constexpr size_t LAG = 32;
    static constexpr size_t START_MOVES = 4;

    void MoveState();
    // Undoes MoveState for the first numbers, if only those were moved.
    static void MoveBack(NState& state, size_t count);

    NState state{};
    size_t position = 0; // in bytes
};

}
