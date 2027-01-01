#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Turns sound into a spectrum and back. Most codecs that lose a part of the sound use it with blocks that overlap by a half.
// Safe to use from several threads.
class NCosineTransform final
{
public:
    // count: of the values in the spectrum. It is even, and only has the factors 2, 3, and 5.
    explicit NCosineTransform(size_t count);

    // Both ways are the same: out[k] is the sum of in[n] * cos(pi / count * (n + 1/2) * (k + 1/2)). in and out can be the same.
    void Run(std::span<const float> in, std::span<float> out) const;
    // Turns a block of twice the size, that already has its window, into a spectrum.
    void Split(std::span<const float> block, std::span<float> spectrum) const;
    // Makes a block of twice the size. With windows whose squares add up to 1, neighbors add up to the sound times count.
    void Join(std::span<const float> spectrum, std::span<float> block) const;
    [[nodiscard]] size_t GetCount() const;

private:
    using NComplex = std::pair<float, float>;

    static constexpr size_t MAX_HALF = 2048;
    static constexpr size_t MAX_FACTOR = 5;

    void Transform(const NComplex* in, NComplex* out, size_t size, size_t stride, const size_t* factor) const;

    size_t count;
    size_t half;
    std::vector<size_t> factors;
    std::vector<NComplex> turns;     // of the inner transform
    std::vector<NComplex> halfTurns; // before and after it
};

}
