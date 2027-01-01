#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Finds where the sound becomes loud all of a sudden. Long blocks would spread noise in front of these places.
class NAttackFinder final
{
public:
    static constexpr size_t STEP = 64; // samples

    explicit NAttackFinder(const std::vector<std::span<const float>>& channels);

    // start and end: samples
    [[nodiscard]] bool HasAttack(size_t start, size_t end) const;

private:
    std::vector<bool> attacks; // for each step
};

}
