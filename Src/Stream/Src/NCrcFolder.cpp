#include "NCrcFolder.h"

#if defined(__x86_64__)
#include <immintrin.h>
#define NOADZIP_CLMUL __attribute__((target("pclmul,sse2")))
#endif

namespace NoAdZip
{

#if defined(__x86_64__)

namespace
{

NOADZIP_CLMUL inline __m128i Load(const quint8* data)
{
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(data));
}

// Moves value forward and adds the data that is there.
NOADZIP_CLMUL inline __m128i Move(__m128i value, __m128i factors, __m128i data)
{
    const __m128i first = _mm_clmulepi64_si128(value, factors, 0x00);
    const __m128i second = _mm_clmulepi64_si128(value, factors, 0x11);
    return _mm_xor_si128(_mm_xor_si128(first, second), data);
}

NOADZIP_CLMUL std::array<quint8, NCrcFolder::RESULT_SIZE> FoldBlocks(quint64 crc, const quint8*& data, size_t& size, const NCrcFolder::NFactors& factors)
{
    constexpr size_t LANE = sizeof(__m128i);
    constexpr size_t STEP = LANE * 4;
    const __m128i far = Load(reinterpret_cast<const quint8*>(factors.far.data()));
    const __m128i near = Load(reinterpret_cast<const quint8*>(factors.near.data()));
    __m128i first = _mm_xor_si128(Load(data), _mm_cvtsi64_si128(static_cast<long long>(crc)));
    __m128i second = Load(data + LANE);
    __m128i third = Load(data + LANE * 2);
    __m128i fourth = Load(data + LANE * 3);
    data += STEP;
    size -= STEP;
    while(size >= STEP)
    {
        first = Move(first, far, Load(data));
        second = Move(second, far, Load(data + LANE));
        third = Move(third, far, Load(data + LANE * 2));
        fourth = Move(fourth, far, Load(data + LANE * 3));
        data += STEP;
        size -= STEP;
    }
    const __m128i result = Move(Move(Move(first, near, second), near, third), near, fourth);
    std::array<quint8, NCrcFolder::RESULT_SIZE> bytes;
    _mm_storeu_si128(reinterpret_cast<__m128i*>(bytes.data()), result);
    return bytes;
}

}

bool NCrcFolder::IsSupported()
{
    static const bool hasClmul = __builtin_cpu_supports("pclmul") != 0;
    return hasClmul;
}

std::array<quint8, NCrcFolder::RESULT_SIZE> NCrcFolder::Fold(quint64 crc, const quint8*& data, size_t& size, const NFactors& factors)
{
    const std::array<quint8, RESULT_SIZE> result = FoldBlocks(crc, data, size, factors);
    return result;
}

#else

bool NCrcFolder::IsSupported()
{
    return false;
}

std::array<quint8, NCrcFolder::RESULT_SIZE> NCrcFolder::Fold([[maybe_unused]] quint64 crc, [[maybe_unused]] const quint8*& data, [[maybe_unused]] size_t& size,
                                                             [[maybe_unused]] const NFactors& factors)
{
    return {};
}

#endif

}
