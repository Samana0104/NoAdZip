#include "NAes.h"

#include <QtEndian>

#if defined(__x86_64__)
#include <immintrin.h>
#define NOADZIP_AES_NI __attribute__((target("aes,sse2")))
#endif

namespace NoAdZip
{

namespace
{

constexpr size_t WORD_SIZE = 4;

// Multiplies by x in the field of AES.
constexpr quint8 Double(quint8 value)
{
    return static_cast<quint8>((value << 1) ^ ((value & 0x80) != 0 ? 0x1B : 0));
}

constexpr quint8 Multiply(quint8 left, quint8 right)
{
    quint8 product = 0;
    while(right != 0)
    {
        product ^= (right & 1) != 0 ? left : 0;
        left = Double(left);
        right >>= 1;
    }
    return product;
}

using NByteTable = std::array<quint8, 256>;
using NWordTable = std::array<quint32, 256>;

constexpr NByteTable SUBSTITUTE = []
{
    // The inverse in the field, then a fixed mix of its bits
    NByteTable table{};
    quint8 value = 1;
    quint8 inverse = 1;
    do
    {
        value = static_cast<quint8>(value ^ Double(value)); // times 3, which reaches every value
        inverse ^= static_cast<quint8>(inverse << 1);       // divided by 3
        inverse ^= static_cast<quint8>(inverse << 2);
        inverse ^= static_cast<quint8>(inverse << 4);
        inverse ^= (inverse & 0x80) != 0 ? 0x09 : 0;
        table[value] = static_cast<quint8>(inverse ^ std::rotl(inverse, 1) ^ std::rotl(inverse, 2) ^ std::rotl(inverse, 3) ^ std::rotl(inverse, 4) ^ 0x63);
    } while(value != 1);
    table[0] = 0x63;
    return table;
}();
static_assert(SUBSTITUTE[0x53] == 0xED);

constexpr NByteTable SUBSTITUTE_BACK = []
{
    NByteTable table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        table[SUBSTITUTE[value]] = static_cast<quint8>(value);
    }
    return table;
}();

// One table does the substitution and the column mix. The other three columns are the same, but rotated.
constexpr NWordTable ENCRYPT_TABLE = []
{
    NWordTable table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        const quint8 byte = SUBSTITUTE[value];
        const quint32 twice = Double(byte);
        table[value] = twice | quint32{ byte } << 8 | quint32{ byte } << 16 | (twice ^ byte) << 24;
    }
    return table;
}();

constexpr NWordTable DECRYPT_TABLE = []
{
    NWordTable table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        const quint8 byte = SUBSTITUTE_BACK[value];
        table[value] = quint32{ Multiply(byte, 14) } | quint32{ Multiply(byte, 9) } << 8 | quint32{ Multiply(byte, 13) } << 16 | quint32{ Multiply(byte, 11) } << 24;
    }
    return table;
}();

void XorBlock(NBlockCipher::NBlock& block, const NBlockCipher::NBlock& other)
{
    for(size_t index = 0; index < block.size(); index++)
    {
        block[index] ^= other[index];
    }
}

// step: 1 to encrypt, 3 to decrypt. It says from which column the next byte comes.
void RunRounds(NBlockCipher::NBlock& block, std::span<const NBlockCipher::NBlock> keys, const NWordTable& table, const NByteTable& lastTable, size_t step)
{
    XorBlock(block, keys.front());
    for(size_t round = 1; round + 1 < keys.size(); round++)
    {
        NBlockCipher::NBlock next;
        for(size_t column = 0; column < WORD_SIZE; column++)
        {
            quint32 word = 0;
            for(size_t row = 0; row < WORD_SIZE; row++)
            {
                word ^= std::rotl(table[block[((column + row * step) % WORD_SIZE) * WORD_SIZE + row]], static_cast<int>(8 * row));
            }
            qToLittleEndian<quint32>(word, next.data() + column * WORD_SIZE);
        }
        block = next;
        XorBlock(block, keys[round]);
    }
    NBlockCipher::NBlock last;
    for(size_t index = 0; index < last.size(); index++)
    {
        const size_t row = index % WORD_SIZE;
        last[index] = lastTable[block[((index / WORD_SIZE + row * step) % WORD_SIZE) * WORD_SIZE + row]];
    }
    block = last;
    XorBlock(block, keys.back());
}

#if defined(NOADZIP_AES_NI)
bool HasAesInstructions()
{
    static const bool hasAes = __builtin_cpu_supports("aes") != 0;
    return hasAes;
}

NOADZIP_AES_NI inline __m128i Load(const NBlockCipher::NBlock& block)
{
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(block.data()));
}

NOADZIP_AES_NI inline void Store(NBlockCipher::NBlock& block, __m128i value)
{
    _mm_storeu_si128(reinterpret_cast<__m128i*>(block.data()), value);
}

constexpr size_t LANES = 8; // blocks that the processor works on at the same time

struct NLanes
{
    __m128i values[LANES]; // std::array warns about the alignment
};

template <bool IS_ENCRYPT>
NOADZIP_AES_NI inline void RunLanes(NLanes& lanes, size_t count, std::span<const NBlockCipher::NBlock> keys)
{
    const __m128i first = Load(keys.front());
    for(size_t lane = 0; lane < count; lane++)
    {
        lanes.values[lane] = _mm_xor_si128(lanes.values[lane], first);
    }
    for(size_t round = 1; round + 1 < keys.size(); round++)
    {
        const __m128i key = Load(keys[round]);
        for(size_t lane = 0; lane < count; lane++)
        {
            lanes.values[lane] = IS_ENCRYPT ? _mm_aesenc_si128(lanes.values[lane], key) : _mm_aesdec_si128(lanes.values[lane], key);
        }
    }
    const __m128i last = Load(keys.back());
    for(size_t lane = 0; lane < count; lane++)
    {
        lanes.values[lane] = IS_ENCRYPT ? _mm_aesenclast_si128(lanes.values[lane], last) : _mm_aesdeclast_si128(lanes.values[lane], last);
    }
}

NOADZIP_AES_NI void EncryptFast(std::span<NBlockCipher::NBlock> blocks, std::span<const NBlockCipher::NBlock> keys)
{
    NLanes lanes;
    for(size_t start = 0; start < blocks.size(); start += LANES)
    {
        const size_t count = std::min(LANES, blocks.size() - start);
        for(size_t lane = 0; lane < count; lane++)
        {
            lanes.values[lane] = Load(blocks[start + lane]);
        }
        RunLanes<true>(lanes, count, keys);
        for(size_t lane = 0; lane < count; lane++)
        {
            Store(blocks[start + lane], lanes.values[lane]);
        }
    }
}

// Each block needs the result of the one before, so there is only one lane.
NOADZIP_AES_NI void EncryptChainFast(std::span<NBlockCipher::NBlock> blocks, NBlockCipher::NBlock& previous, std::span<const NBlockCipher::NBlock> keys)
{
    NLanes lanes;
    lanes.values[0] = Load(previous);
    for(NBlockCipher::NBlock& block : blocks)
    {
        lanes.values[0] = _mm_xor_si128(lanes.values[0], Load(block));
        RunLanes<true>(lanes, 1, keys);
        Store(block, lanes.values[0]);
    }
    Store(previous, lanes.values[0]);
}

NOADZIP_AES_NI void DecryptChainFast(std::span<NBlockCipher::NBlock> blocks, NBlockCipher::NBlock& previous, std::span<const NBlockCipher::NBlock> keys)
{
    NLanes lanes;
    __m128i last = Load(previous);
    for(size_t start = 0; start < blocks.size(); start += LANES)
    {
        const size_t count = std::min(LANES, blocks.size() - start);
        for(size_t lane = 0; lane < count; lane++)
        {
            lanes.values[lane] = Load(blocks[start + lane]);
        }
        RunLanes<false>(lanes, count, keys);
        for(size_t lane = 0; lane < count; lane++)
        {
            const __m128i encrypted = Load(blocks[start + lane]);
            Store(blocks[start + lane], _mm_xor_si128(lanes.values[lane], last));
            last = encrypted;
        }
    }
    Store(previous, last);
}
#endif

}

NAes::NAes(const QByteArray& key)
    : rounds(static_cast<size_t>(key.size()) / WORD_SIZE + 6)
{
    Q_ASSERT(key.size() == 16 || key.size() == 24 || key.size() == 32);
    const size_t keyWords = static_cast<size_t>(key.size()) / WORD_SIZE;
    const size_t totalWords = (this->rounds + 1) * WORD_SIZE;
    std::array<std::array<quint8, WORD_SIZE>, (MAX_ROUNDS + 1) * WORD_SIZE> words{};
    std::memcpy(words.data(), key.constData(), static_cast<size_t>(key.size()));
    quint8 roundValue = 1;
    for(size_t index = keyWords; index < totalWords; index++)
    {
        std::array<quint8, WORD_SIZE> word = words[index - 1];
        const bool isStart = index % keyWords == 0;
        if(isStart)
        {
            std::ranges::rotate(word, word.begin() + 1);
        }
        if(isStart || (keyWords > 6 && index % keyWords == 4))
        {
            for(quint8& byte : word)
            {
                byte = SUBSTITUTE[byte];
            }
        }
        if(isStart)
        {
            word[0] ^= roundValue;
            roundValue = Double(roundValue);
        }
        for(size_t byte = 0; byte < WORD_SIZE; byte++)
        {
            words[index][byte] = words[index - keyWords][byte] ^ word[byte];
        }
    }
    std::memcpy(this->encryptKeys.data(), words.data(), totalWords * WORD_SIZE);

    // Decryption uses the keys in reverse order. The ones in the middle go through the inverse column mix.
    for(size_t round = 0; round <= this->rounds; round++)
    {
        NBlock roundKey = this->encryptKeys[this->rounds - round];
        if(round > 0 && round < this->rounds)
        {
            for(size_t column = 0; column < WORD_SIZE; column++)
            {
                quint32 word = 0;
                for(size_t row = 0; row < WORD_SIZE; row++)
                {
                    word ^= std::rotl(DECRYPT_TABLE[SUBSTITUTE[roundKey[column * WORD_SIZE + row]]], static_cast<int>(8 * row));
                }
                qToLittleEndian<quint32>(word, roundKey.data() + column * WORD_SIZE);
            }
        }
        this->decryptKeys[round] = roundKey;
    }
}

void NAes::EncryptPlain(NBlock& block) const
{
    RunRounds(block, std::span(this->encryptKeys).first(this->rounds + 1), ENCRYPT_TABLE, SUBSTITUTE, 1);
}

void NAes::DecryptPlain(NBlock& block) const
{
    RunRounds(block, std::span(this->decryptKeys).first(this->rounds + 1), DECRYPT_TABLE, SUBSTITUTE_BACK, 3);
}

void NAes::Encrypt(std::span<NBlock> blocks) const
{
#if defined(NOADZIP_AES_NI)
    if(HasAesInstructions())
    {
        EncryptFast(blocks, std::span(this->encryptKeys).first(this->rounds + 1));
        return;
    }
#endif
    for(NBlock& block : blocks)
    {
        EncryptPlain(block);
    }
}

void NAes::EncryptChain(std::span<NBlock> blocks, NBlock& previous) const
{
#if defined(NOADZIP_AES_NI)
    if(HasAesInstructions())
    {
        EncryptChainFast(blocks, previous, std::span(this->encryptKeys).first(this->rounds + 1));
        return;
    }
#endif
    for(NBlock& block : blocks)
    {
        XorBlock(block, previous);
        EncryptPlain(block);
        previous = block;
    }
}

void NAes::DecryptChain(std::span<NBlock> blocks, NBlock& previous) const
{
#if defined(NOADZIP_AES_NI)
    if(HasAesInstructions())
    {
        DecryptChainFast(blocks, previous, std::span(this->decryptKeys).first(this->rounds + 1));
        return;
    }
#endif
    for(NBlock& block : blocks)
    {
        const NBlock encrypted = block;
        DecryptPlain(block);
        XorBlock(block, previous);
        previous = encrypted;
    }
}

}
