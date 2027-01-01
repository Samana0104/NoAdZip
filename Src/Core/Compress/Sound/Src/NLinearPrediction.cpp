#include "NLinearPrediction.h"

namespace NoAdZip
{

std::vector<double> NLinearPrediction::MakeWindow(size_t size, double share)
{
    std::vector<double> window(size, 1);
    const size_t slope = static_cast<size_t>(share / 2 * static_cast<double>(size));
    for(size_t index = 0; index < slope; index++)
    {
        const double value = 0.5 - 0.5 * std::cos(std::numbers::pi * (static_cast<double>(index) + 0.5) / static_cast<double>(slope));
        window[index] = value;
        window[size - 1 - index] = value;
    }
    return window;
}

NLinearPrediction::NResult NLinearPrediction::Analyze(std::span<const qint32> samples, std::span<const double> window, size_t maxOrder)
{
    // How similar the sound is to itself a few samples later
    constexpr size_t LAG_COUNT = MAX_ORDER + 1;
    std::vector<double> values(samples.size() + LAG_COUNT); // starts with zeros
    for(size_t index = 0; index < samples.size(); index++)
    {
        values[index + LAG_COUNT] = samples[index] * window[index];
    }
    std::array<double, LAG_COUNT> similar{};
    for(size_t index = LAG_COUNT; index < values.size(); index++)
    {
        const double value = values[index];
        const double* const past = values.data() + index - MAX_ORDER;
        for(size_t place = 0; place < LAG_COUNT; place++)
        {
            similar[place] += value * past[place];
        }
    }
    std::ranges::reverse(similar);

    // The method of Levinson and Durbin adds one factor in each step.
    NResult result;
    double error = similar[0];
    std::array<double, MAX_ORDER> factors{};
    for(size_t order = 0; order < std::min(maxOrder, samples.size()) && error > 0; order++)
    {
        double rest = similar[order + 1];
        for(size_t index = 0; index < order; index++)
        {
            rest -= factors[index] * similar[order - index];
        }
        const double added = rest / error;
        const std::array<double, MAX_ORDER> old = factors;
        factors[order] = added;
        for(size_t index = 0; index < order; index++)
        {
            factors[index] = old[index] - added * old[order - 1 - index];
        }
        error *= 1 - added * added;
        result.factors[order] = factors;
        result.errors[order] = std::max(error, 0.0);
        result.maxOrder = order + 1;
    }
    return result;
}

std::optional<NLinearPrediction::NFactors> NLinearPrediction::Round(const NResult& result, size_t order, unsigned precision, unsigned maxShift)
{
    const std::span<const double> factors = std::span(result.factors[order - 1]).first(order);
    const double largest = std::abs(std::ranges::max(factors, {}, [](double factor)
                                                     {
                                                         return std::abs(factor);
                                                     }));
    if(!(largest > 0) || !std::isfinite(largest))
    {
        return std::nullopt;
    }
    int exponent = 0;
    static_cast<void>(std::frexp(largest, &exponent));
    const int shift = std::min(static_cast<int>(precision) - 1 - exponent, static_cast<int>(maxShift));
    if(shift < 0)
    {
        return std::nullopt;
    }
    NFactors rounded;
    rounded.order = order;
    rounded.shift = static_cast<unsigned>(shift);
    const double limit = std::ldexp(1, static_cast<int>(precision) - 1);
    double rest = 0; // that rounding lost goes to the next factor
    for(size_t index = 0; index < order; index++)
    {
        rest += std::ldexp(factors[index], shift);
        const double value = std::clamp(std::round(rest), -limit, limit - 1);
        rounded.values[index] = static_cast<qint32>(value);
        rest -= value;
    }
    return rounded;
}

}
