#include "NHmacChain.h"

#include <QtEndian>

#if defined(__x86_64__)
#include <immintrin.h>
#define NOADZIP_SHA_NI __attribute__((target("sha,sse4.1")))
#endif

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

template <typename NWord, size_t COUNT>
using NState = std::array<NWord, COUNT>;
template <typename NWord>
using NBlock = std::array<NWord, 16>;

// The first bits behind the point of the cube roots of the first primes
constexpr std::array<quint64, 80> SUMS{
    0x428A2F98D728AE22, 0x7137449123EF65CD, 0xB5C0FBCFEC4D3B2F, 0xE9B5DBA58189DBBC, 0x3956C25BF348B538, 0x59F111F1B605D019, 0x923F82A4AF194F9B, 0xAB1C5ED5DA6D8118,
    0xD807AA98A3030242, 0x12835B0145706FBE, 0x243185BE4EE4B28C, 0x550C7DC3D5FFB4E2, 0x72BE5D74F27B896F, 0x80DEB1FE3B1696B1, 0x9BDC06A725C71235, 0xC19BF174CF692694,
    0xE49B69C19EF14AD2, 0xEFBE4786384F25E3, 0x0FC19DC68B8CD5B5, 0x240CA1CC77AC9C65, 0x2DE92C6F592B0275, 0x4A7484AA6EA6E483, 0x5CB0A9DCBD41FBD4, 0x76F988DA831153B5,
    0x983E5152EE66DFAB, 0xA831C66D2DB43210, 0xB00327C898FB213F, 0xBF597FC7BEEF0EE4, 0xC6E00BF33DA88FC2, 0xD5A79147930AA725, 0x06CA6351E003826F, 0x142929670A0E6E70,
    0x27B70A8546D22FFC, 0x2E1B21385C26C926, 0x4D2C6DFC5AC42AED, 0x53380D139D95B3DF, 0x650A73548BAF63DE, 0x766A0ABB3C77B2A8, 0x81C2C92E47EDAEE6, 0x92722C851482353B,
    0xA2BFE8A14CF10364, 0xA81A664BBC423001, 0xC24B8B70D0F89791, 0xC76C51A30654BE30, 0xD192E819D6EF5218, 0xD69906245565A910, 0xF40E35855771202A, 0x106AA07032BBD1B8,
    0x19A4C116B8D2D0C8, 0x1E376C085141AB53, 0x2748774CDF8EEB99, 0x34B0BCB5E19B48A8, 0x391C0CB3C5C95A63, 0x4ED8AA4AE3418ACB, 0x5B9CCA4F7763E373, 0x682E6FF3D6B2B8A3,
    0x748F82EE5DEFB2FC, 0x78A5636F43172F60, 0x84C87814A1F0AB72, 0x8CC702081A6439EC, 0x90BEFFFA23631E28, 0xA4506CEBDE82BDE9, 0xBEF9A3F7B2C67915, 0xC67178F2E372532B,
    0xCA273ECEEA26619C, 0xD186B8C721C0C207, 0xEADA7DD6CDE0EB1E, 0xF57D4F7FEE6ED178, 0x06F067AA72176FBA, 0x0A637DC5A2C898A6, 0x113F9804BEF90DAE, 0x1B710B35131C471B,
    0x28DB77F523047D84, 0x32CAAB7B40C72493, 0x3C9EBE0A15C9BEBC, 0x431D67C49C100D4C, 0x4CC5D4BECB3E42B6, 0x597F299CFC657E2A, 0x5FCB6FAB3AD6FAEC, 0x6C44198C4A475817
};

constexpr std::array<quint32, 64> SHORT_SUMS = []
{
    std::array<quint32, 64> sums{};
    for(size_t index = 0; index < sums.size(); index++)
    {
        sums[index] = static_cast<quint32>(SUMS[index] >> 32);
    }
    return sums;
}();

// How far SHA-2 turns its words: three turns each for two mixes of the state, and two turns and a shift for the data
struct NTurns
{
    std::array<int, 3> first;
    std::array<int, 3> fifth;
    std::array<int, 3> old;
    std::array<int, 3> recent;
};

constexpr NTurns SHORT_TURNS{ { 2, 13, 22 }, { 6, 11, 25 }, { 7, 18, 3 }, { 17, 19, 10 } };
constexpr NTurns LONG_TURNS{ { 28, 34, 39 }, { 14, 18, 41 }, { 1, 8, 7 }, { 19, 61, 6 } };

// SHA-256, and SHA-512 with longer words
template <typename NWord, size_t ROUNDS>
void CompressSha2(NState<NWord, 8>& state, NBlock<NWord> words, const std::array<NWord, ROUNDS>& sums, const NTurns& turns)
{
    const auto turn = [](NWord value, const std::array<int, 3>& by)
    {
        return std::rotr(value, by[0]) ^ std::rotr(value, by[1]) ^ std::rotr(value, by[2]);
    };
    const auto mix = [](NWord value, const std::array<int, 3>& by)
    {
        return std::rotr(value, by[0]) ^ std::rotr(value, by[1]) ^ (value >> by[2]);
    };
    auto [a, b, c, d, e, f, g, h] = state;
    for(size_t round = 0; round < ROUNDS; round++)
    {
        NWord& word = words[round % 16];
        if(round >= 16)
        {
            word += mix(words[(round + 1) % 16], turns.old) + words[(round + 9) % 16] + mix(words[(round + 14) % 16], turns.recent);
        }
        const NWord one = h + turn(e, turns.fifth) + ((e & f) ^ (~e & g)) + sums[round] + word;
        const NWord two = turn(a, turns.first) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + one;
        d = c;
        c = b;
        b = a;
        a = one + two;
    }
    const NState<NWord, 8> added{ a, b, c, d, e, f, g, h };
    for(size_t index = 0; index < state.size(); index++)
    {
        state[index] += added[index];
    }
}

void CompressSha1(NState<quint32, 5>& state, NBlock<quint32> words)
{
    constexpr size_t ROUNDS = 80;
    constexpr size_t ROUNDS_PER_KIND = 20;
    auto [a, b, c, d, e] = state;
    for(size_t round = 0; round < ROUNDS; round++)
    {
        quint32& word = words[round % 16];
        if(round >= 16)
        {
            word = std::rotl(words[(round + 13) % 16] ^ words[(round + 8) % 16] ^ words[(round + 2) % 16] ^ word, 1);
        }
        quint32 mixed = (b ^ c ^ d) + 0xCA62C1D6;
        switch(round / ROUNDS_PER_KIND)
        {
        case 0:
            mixed = ((b & c) | (~b & d)) + 0x5A827999;
            break;
        case 1:
            mixed = (b ^ c ^ d) + 0x6ED9EBA1;
            break;
        case 2:
            mixed = ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC;
            break;
        default:
            break;
        }
        const quint32 next = std::rotl(a, 5) + mixed + e + word;
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = next;
    }
    const NState<quint32, 5> added{ a, b, c, d, e };
    for(size_t index = 0; index < state.size(); index++)
    {
        state[index] += added[index];
    }
}

#if defined(NOADZIP_SHA_NI)

// A register in an array loses its alignment without this.
struct NFourWords
{
    __m128i value;
};

bool HasShaInstructions()
{
    constexpr int FEATURE_LEAF = 7;
    constexpr quint32 SHA_BIT = quint32{ 1 } << 29;
    static const bool hasSha = []
    {
        // Older compilers do not know the name "sha" here.
        quint32 a = 0;
        quint32 b = 0;
        quint32 c = 0;
        quint32 d = 0;
        __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        if(a < FEATURE_LEAF)
        {
            return false;
        }
        __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(FEATURE_LEAF), "c"(0));
        return (b & SHA_BIT) != 0 && __builtin_cpu_supports("sse4.1") != 0;
    }();
    return hasSha;
}

NOADZIP_SHA_NI void CompressSha256Fast(NState<quint32, 8>& state, const NBlock<quint32>& words)
{
    constexpr size_t GROUPS = 16; // of four rounds
    std::array<NFourWords, 4> data;
    for(size_t index = 0; index < data.size(); index++)
    {
        data[index].value = _mm_loadu_si128(reinterpret_cast<const __m128i*>(words.data() + 4 * index));
    }
    // The instructions want the words as ABEF and CDGH.
    const __m128i start = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state.data())), 0xB1);
    const __m128i end = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state.data() + 4)), 0x1B);
    const __m128i firstStart = _mm_alignr_epi8(start, end, 8);
    const __m128i secondStart = _mm_blend_epi16(end, start, 0xF0);
    __m128i first = firstStart;
    __m128i second = secondStart;
    for(size_t group = 0; group < GROUPS; group++)
    {
        __m128i& current = data[group % 4].value;
        if(group >= 4)
        {
            const __m128i before = data[(group + 3) % 4].value;
            const __m128i middle = _mm_alignr_epi8(before, data[(group + 2) % 4].value, 4);
            current = _mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(current, data[(group + 1) % 4].value), middle), before);
        }
        const __m128i added = _mm_add_epi32(current, _mm_loadu_si128(reinterpret_cast<const __m128i*>(SHORT_SUMS.data() + 4 * group)));
        second = _mm_sha256rnds2_epu32(second, first, added);
        first = _mm_sha256rnds2_epu32(first, second, _mm_shuffle_epi32(added, 0x0E));
    }
    first = _mm_shuffle_epi32(_mm_add_epi32(first, firstStart), 0x1B);
    second = _mm_shuffle_epi32(_mm_add_epi32(second, secondStart), 0xB1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data()), _mm_blend_epi16(first, second, 0xF0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data() + 4), _mm_alignr_epi8(second, first, 8));
}

// Four rounds. The instruction needs the kind of the rounds as a constant.
NOADZIP_SHA_NI inline __m128i RunSha1Rounds(__m128i state, __m128i added, size_t kind)
{
    __m128i next;
    switch(kind)
    {
    case 0:
        next = _mm_sha1rnds4_epu32(state, added, 0);
        break;
    case 1:
        next = _mm_sha1rnds4_epu32(state, added, 1);
        break;
    case 2:
        next = _mm_sha1rnds4_epu32(state, added, 2);
        break;
    default:
        next = _mm_sha1rnds4_epu32(state, added, 3);
        break;
    }
    return next;
}

NOADZIP_SHA_NI void CompressSha1Fast(NState<quint32, 5>& state, const NBlock<quint32>& words)
{
    constexpr size_t GROUPS = 20; // of four rounds
    constexpr size_t GROUPS_PER_KIND = 5;
    constexpr int REVERSE = 0x1B;
    std::array<NFourWords, 4> data;
    for(size_t index = 0; index < data.size(); index++)
    {
        data[index].value = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(words.data() + 4 * index)), REVERSE);
    }
    const __m128i start = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state.data())), REVERSE);
    const __m128i lastStart = _mm_set_epi32(static_cast<int>(state[4]), 0, 0, 0);
    __m128i current = start;
    __m128i before = start; // the state of the group before, which the last word comes from
    for(size_t group = 0; group < GROUPS; group++)
    {
        __m128i& word = data[group % 4].value;
        if(group >= 4)
        {
            word = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(word, data[(group + 1) % 4].value), data[(group + 2) % 4].value), data[(group + 3) % 4].value);
        }
        const __m128i added = group == 0 ? _mm_add_epi32(lastStart, word) : _mm_sha1nexte_epu32(before, word);
        before = current;
        current = RunSha1Rounds(current, added, group / GROUPS_PER_KIND);
    }
    const __m128i last = _mm_sha1nexte_epu32(before, lastStart);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data()), _mm_shuffle_epi32(_mm_add_epi32(current, start), REVERSE));
    state[4] = static_cast<quint32>(_mm_extract_epi32(last, 3));
}

#endif

// What one kind of hash needs
struct NSha1Kind
{
    using NWord = quint32;
    static constexpr size_t WORDS = 5;
    static constexpr size_t RESULT_WORDS = 5;
    static constexpr NState<NWord, WORDS> START{ 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };

    static void Compress(NState<NWord, WORDS>& state, const NBlock<NWord>& words)
    {
#if defined(NOADZIP_SHA_NI)
        if(HasShaInstructions())
        {
            CompressSha1Fast(state, words);
            return;
        }
#endif
        CompressSha1(state, words);
    }
};

struct NSha256Kind
{
    using NWord = quint32;
    static constexpr size_t WORDS = 8;
    static constexpr size_t RESULT_WORDS = 8;
    static constexpr NState<NWord, WORDS> START{ 0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };

    static void Compress(NState<NWord, WORDS>& state, const NBlock<NWord>& words)
    {
#if defined(NOADZIP_SHA_NI)
        if(HasShaInstructions())
        {
            CompressSha256Fast(state, words);
            return;
        }
#endif
        CompressSha2(state, words, SHORT_SUMS, SHORT_TURNS);
    }
};

struct NSha512Kind
{
    using NWord = quint64;
    static constexpr size_t WORDS = 8;
    static constexpr size_t RESULT_WORDS = 8;
    static constexpr NState<NWord, WORDS> START{ 0x6A09E667F3BCC908, 0xBB67AE8584CAA73B, 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1, 0x510E527FADE682D1, 0x9B05688C2B3E6C1F, 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179 };

    static void Compress(NState<NWord, WORDS>& state, const NBlock<NWord>& words)
    {
        CompressSha2(state, words, SUMS, LONG_TURNS);
    }
};

struct NSha384Kind
{
    using NWord = quint64;
    static constexpr size_t WORDS = 8;
    static constexpr size_t RESULT_WORDS = 6;
    static constexpr NState<NWord, WORDS> START{ 0xCBBB9D5DC1059ED8, 0x629A292A367CD507, 0x9159015A3070DD17, 0x152FECD8F70E5939, 0x67332667FFC00B31, 0x8EB44A8768581511, 0xDB0C2E0D64F98FA7, 0x47B5481DBEFA4FA4 };

    static void Compress(NState<NWord, WORDS>& state, const NBlock<NWord>& words)
    {
        CompressSha2(state, words, SUMS, LONG_TURNS);
    }
};

// Calls action with the kind.
template <typename NAction>
void WithKind(NHash::Algorithm algorithm, const NAction& action)
{
    switch(algorithm)
    {
    case NHash::Sha1:
        action(NSha1Kind());
        break;
    case NHash::Sha256:
        action(NSha256Kind());
        break;
    case NHash::Sha384:
        action(NSha384Kind());
        break;
    case NHash::Sha512:
        action(NSha512Kind());
        break;
    default:
        ThrowUnsupported(QStringLiteral("HMAC %1").arg(static_cast<int>(algorithm)));
    }
}

template <typename NKind>
NState<typename NKind::NWord, NKind::WORDS> TakeState(const std::array<quint64, 8>& kept)
{
    NState<typename NKind::NWord, NKind::WORDS> state;
    for(size_t index = 0; index < state.size(); index++)
    {
        state[index] = static_cast<typename NKind::NWord>(kept[index]);
    }
    return state;
}

// Hashes the end of the data. state has already seen one block.
template <typename NKind>
void Finish(NState<typename NKind::NWord, NKind::WORDS>& state, QByteArray data)
{
    using NWord = typename NKind::NWord;
    constexpr qsizetype BLOCK_SIZE = sizeof(NBlock<NWord>);
    constexpr quint64 BYTE_BITS = 8;
    const quint64 bits = static_cast<quint64>(BLOCK_SIZE + data.size()) * BYTE_BITS;
    data += static_cast<char>(0x80);
    const qsizetype used = data.size() + static_cast<qsizetype>(2 * sizeof(NWord)); // the size has two words
    data.resize((used + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE, '\0');
    qToBigEndian<quint64>(bits, data.data() + data.size() - sizeof(bits));
    for(qsizetype pos = 0; pos < data.size(); pos += BLOCK_SIZE)
    {
        NBlock<NWord> words;
        qFromBigEndian<NWord>(data.constData() + pos, static_cast<qsizetype>(words.size()), words.data());
        NKind::Compress(state, words);
    }
}

}

NHmacChain::NHmacChain(const QCryptographicHash::Algorithm algorithm, const QByteArray& password)
    : algorithm(algorithm)
{
    WithKind(algorithm, [this, &password](const auto kind)
             {
                 using NKind = std::remove_const_t<decltype(kind)>;
                 using NWord = typename NKind::NWord;
                 constexpr qsizetype BLOCK_SIZE = sizeof(NBlock<NWord>);
                 constexpr char INNER_MASK = 0x36;
                 constexpr char OUTER_MASK = 0x5C;
                 this->hashSize = static_cast<qsizetype>(NKind::RESULT_WORDS * sizeof(NWord));
                 QByteArray key = password.size() > BLOCK_SIZE ? NHash::hash(password, this->algorithm) : password;
                 key.resize(BLOCK_SIZE, '\0');
                 const auto start = [&key](const char mask, std::array<quint64, 8>& kept)
                 {
                     QByteArray masked = key;
                     for(char& byte : masked)
                     {
                         byte = static_cast<char>(byte ^ mask);
                     }
                     NBlock<NWord> words;
                     qFromBigEndian<NWord>(masked.constData(), static_cast<qsizetype>(words.size()), words.data());
                     NState<NWord, NKind::WORDS> state = NKind::START;
                     NKind::Compress(state, words);
                     std::ranges::copy(state, kept.begin());
                 };
                 start(INNER_MASK, this->inner);
                 start(OUTER_MASK, this->outer);
             });
}

bool NHmacChain::Supports(const QCryptographicHash::Algorithm algorithm)
{
    return algorithm == NHash::Sha1 || algorithm == NHash::Sha256 || algorithm == NHash::Sha384 || algorithm == NHash::Sha512;
}

QByteArray NHmacChain::Hash(const QByteArray& data) const
{
    QByteArray result(this->hashSize, Qt::Uninitialized);
    WithKind(this->algorithm, [this, &data, &result](const auto kind)
             {
                 using NKind = std::remove_const_t<decltype(kind)>;
                 using NWord = typename NKind::NWord;
                 auto state = TakeState<NKind>(this->inner);
                 Finish<NKind>(state, data);
                 qToBigEndian<NWord>(state.data(), NKind::RESULT_WORDS, result.data());
                 state = TakeState<NKind>(this->outer);
                 Finish<NKind>(state, result);
                 qToBigEndian<NWord>(state.data(), NKind::RESULT_WORDS, result.data());
             });
    return result;
}

void NHmacChain::Run(QByteArray& last, QByteArray& sum, const int rounds) const
{
    if(last.size() != this->hashSize || sum.size() != this->hashSize)
    {
        ThrowDamaged();
    }
    WithKind(this->algorithm, [this, &last, &sum, rounds](const auto kind)
             {
                 using NKind = std::remove_const_t<decltype(kind)>;
                 using NWord = typename NKind::NWord;
                 constexpr size_t COUNT = NKind::RESULT_WORDS;
                 constexpr quint64 BYTE_BITS = 8;
                 const auto innerStart = TakeState<NKind>(this->inner);
                 const auto outerStart = TakeState<NKind>(this->outer);
                 // A hash always fits into one block: the hash, a mark behind it, and the size in bits at the end
                 NBlock<NWord> words{};
                 words[COUNT] = NWord{ 1 } << (std::numeric_limits<NWord>::digits - 1);
                 words.back() = static_cast<NWord>((sizeof(words) + COUNT * sizeof(NWord)) * BYTE_BITS);
                 std::array<NWord, COUNT> total;
                 qFromBigEndian<NWord>(last.constData(), COUNT, words.data());
                 qFromBigEndian<NWord>(sum.constData(), COUNT, total.data());
                 for(int round = 0; round < rounds; round++)
                 {
                     auto state = innerStart;
                     NKind::Compress(state, words);
                     std::copy_n(state.begin(), COUNT, words.begin());
                     state = outerStart;
                     NKind::Compress(state, words);
                     std::copy_n(state.begin(), COUNT, words.begin());
                     for(size_t index = 0; index < COUNT; index++)
                     {
                         total[index] ^= words[index];
                     }
                 }
                 qToBigEndian<NWord>(words.data(), COUNT, last.data());
                 qToBigEndian<NWord>(total.data(), COUNT, sum.data());
             });
}

}
