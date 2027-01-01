#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Finds factors that predict a sample from the ones before it.
class NLinearPrediction final
{
public:
    static constexpr size_t MAX_ORDER = 15;

    // For each order from 1 on: the factors, for the newest sample first, and how much of the sound they leave
    struct NResult
    {
        std::array<std::array<double, MAX_ORDER>, MAX_ORDER> factors{};
        std::array<double, MAX_ORDER> errors{};
        size_t maxOrder = 0; // 0 for silence
    };
    // Factors as whole numbers. The sum has to be divided by 2^shift.
    struct NFactors
    {
        std::array<qint32, MAX_ORDER> values{};
        size_t order = 0;
        unsigned shift = 0;
    };

    NLinearPrediction() = delete;

    // Rises and falls like a cosine at both ends. share: of the length that both slopes take together
    [[nodiscard]] static std::vector<double> MakeWindow(size_t size, double share);
    // window: as long as the samples
    [[nodiscard]] static NResult Analyze(std::span<const qint32> samples, std::span<const double> window, size_t maxOrder);
    // precision: the bits of a factor with its sign. Returns nullopt if the factors do not fit.
    [[nodiscard]] static std::optional<NFactors> Round(const NResult& result, size_t order, unsigned precision, unsigned maxShift);
};

}
