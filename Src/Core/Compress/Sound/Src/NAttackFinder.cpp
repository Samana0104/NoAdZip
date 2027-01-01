#include "NAttackFinder.h"

namespace NoAdZip
{

NAttackFinder::NAttackFinder(const std::vector<std::span<const float>>& channels)
    : attacks(channels.front().size() / STEP)
{
    constexpr size_t PAST = 6;
    constexpr float GROWTH = 8;
    constexpr float QUIET = 1e-6F; // the mean square below which nothing counts
    for(const std::span<const float> samples : channels)
    {
        std::vector<float> energies(this->attacks.size());
        for(size_t step = 0; step < energies.size(); step++)
        {
            // Low tones are hidden better, and hardly grow at once.
            for(size_t index = std::max<size_t>(2, step * STEP); index < (step + 1) * STEP; index++)
            {
                const float change = samples[index] - 2 * samples[index - 1] + samples[index - 2];
                energies[step] += change * change;
            }
            const size_t past = std::min(step, PAST);
            const float before = std::accumulate(energies.begin() + static_cast<ptrdiff_t>(step - past), energies.begin() + static_cast<ptrdiff_t>(step), 0.0F) / static_cast<float>(std::max<size_t>(past, 1));
            this->attacks[step] = this->attacks[step] || energies[step] > GROWTH * std::max(before, QUIET * STEP);
        }
    }
}

bool NAttackFinder::HasAttack(size_t start, size_t end) const
{
    const auto last = this->attacks.begin() + static_cast<ptrdiff_t>(std::min(end / STEP, this->attacks.size()));
    const auto found = std::find(this->attacks.begin() + static_cast<ptrdiff_t>(start / STEP), last, true);
    return found != last;
}

}
