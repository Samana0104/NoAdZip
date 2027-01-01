#include "NCosineTransform.h"

namespace NoAdZip
{

namespace
{

using NComplex = std::pair<float, float>;

[[nodiscard]] NComplex operator*(const NComplex& first, const NComplex& second)
{
    return { first.first * second.first - first.second * second.second, first.first * second.second + first.second * second.first };
}

[[nodiscard]] NComplex operator+(const NComplex& first, const NComplex& second)
{
    return { first.first + second.first, first.second + second.second };
}

[[nodiscard]] NComplex operator-(const NComplex& first, const NComplex& second)
{
    return { first.first - second.first, first.second - second.second };
}

[[nodiscard]] NComplex MakeTurn(double part)
{
    const double angle = -2 * std::numbers::pi * part;
    return { static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)) };
}

}

NCosineTransform::NCosineTransform(size_t count)
    : count(count)
    , half(count / 2)
{
    size_t rest = this->half;
    for(const size_t factor : { 4, 2, 3, 5 })
    {
        while(rest % factor == 0)
        {
            this->factors.push_back(factor);
            rest /= factor;
        }
    }
    for(size_t index = 0; index < this->half; index++)
    {
        this->turns.push_back(MakeTurn(static_cast<double>(index) / static_cast<double>(this->half)));
        this->halfTurns.push_back(MakeTurn(static_cast<double>(8 * index + 1) / static_cast<double>(16 * count)));
    }
}

size_t NCosineTransform::GetCount() const
{
    return this->count;
}

void NCosineTransform::Transform(const NComplex* in, NComplex* out, size_t size, size_t stride, const size_t* factor) const
{
    if(size == 1)
    {
        *out = *in;
        return;
    }
    const size_t parts = *factor;
    const size_t partSize = size / parts;
    for(size_t part = 0; part < parts; part++)
    {
        Transform(in + part * stride, out + part * partSize, partSize, stride * parts, factor + 1);
    }
    const NComplex* const turn = this->turns.data();
    if(parts == 2)
    {
        for(size_t index = 0; index < partSize; index++)
        {
            const NComplex other = out[index + partSize] * turn[index * stride];
            out[index + partSize] = out[index] - other;
            out[index] = out[index] + other;
        }
    }
    else if(parts == 4)
    {
        for(size_t index = 0; index < partSize; index++)
        {
            const NComplex second = out[index + partSize] * turn[index * stride];
            const NComplex third = out[index + 2 * partSize] * turn[2 * index * stride];
            const NComplex fourth = out[index + 3 * partSize] * turn[3 * index * stride];
            const NComplex evenSum = out[index] + third;
            const NComplex evenRest = out[index] - third;
            const NComplex oddSum = second + fourth;
            const NComplex oddRest = second - fourth;
            out[index] = evenSum + oddSum;
            out[index + 2 * partSize] = evenSum - oddSum;
            out[index + partSize] = { evenRest.first + oddRest.second, evenRest.second - oddRest.first };
            out[index + 3 * partSize] = { evenRest.first - oddRest.second, evenRest.second + oddRest.first };
        }
    }
    else
    {
        for(size_t index = 0; index < partSize; index++)
        {
            std::array<NComplex, MAX_FACTOR> old;
            for(size_t part = 0; part < parts; part++)
            {
                old[part] = out[index + part * partSize];
            }
            for(size_t place = 0; place < parts; place++)
            {
                NComplex sum = old[0];
                for(size_t part = 1; part < parts; part++)
                {
                    sum = sum + old[part] * turn[part * (index + place * partSize) * stride % this->half];
                }
                out[index + place * partSize] = sum;
            }
        }
    }
}

void NCosineTransform::Run(std::span<const float> in, std::span<float> out) const
{
    std::array<NComplex, MAX_HALF> first;  // NOLINT: filled below
    std::array<NComplex, MAX_HALF> second; // NOLINT
    for(size_t index = 0; index < this->half; index++)
    {
        first[index] = NComplex{ in[2 * index], in[this->count - 1 - 2 * index] } * this->halfTurns[index];
    }
    Transform(first.data(), second.data(), this->half, 1, this->factors.data());
    for(size_t index = 0; index < this->half; index++)
    {
        const NComplex value = second[index] * this->halfTurns[index];
        out[2 * index] = value.first;
        out[this->count - 1 - 2 * index] = -value.second;
    }
}

void NCosineTransform::Split(std::span<const float> block, std::span<float> spectrum) const
{
    std::array<float, 2 * MAX_HALF> folded; // NOLINT: filled below
    const size_t size = this->count;
    for(size_t index = 0; index < this->half; index++)
    {
        folded[index] = -block[size + this->half - 1 - index] - block[size + this->half + index];
        folded[this->half + index] = block[index] - block[size - 1 - index];
    }
    Run(std::span(folded).first(size), spectrum);
}

void NCosineTransform::Join(std::span<const float> spectrum, std::span<float> block) const
{
    std::array<float, 2 * MAX_HALF> folded; // NOLINT: filled below
    const size_t size = this->count;
    Run(spectrum, std::span(folded).first(size));
    for(size_t index = 0; index < this->half; index++)
    {
        block[index] = folded[this->half + index];
        block[size - 1 - index] = -folded[this->half + index];
        block[size + this->half - 1 - index] = -folded[index];
        block[size + this->half + index] = -folded[index];
    }
}

}
